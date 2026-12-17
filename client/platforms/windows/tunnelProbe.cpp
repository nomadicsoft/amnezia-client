#include "tunnelProbe.h"

#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QSslSocket>
#include <QUdpSocket>
#include <QtEndian>
#include <memory>
#include <utility>

#include "core/network/tunnelCheckPackets.h"

namespace
{
    constexpr int maxResponse = 16384;
}

TunnelProbe::TunnelProbe(QObject *parent)
    : TunnelProbe({ { "detectportal.firefox.com", "/success.txt", "success\n" },
                    { "www.apple.com", "/library/test/success.html",
                      "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>" } },
                  53, 443, parent)
{
}

TunnelProbe::TunnelProbe(QList<Endpoint> endpoints, quint16 dnsPort, quint16 httpsPort, QObject *parent)
    : QObject(parent), m_endpoints(std::move(endpoints)), m_dnsPort(dnsPort), m_httpsPort(httpsPort)
{
}

void TunnelProbe::setInterface(const QString &name, const QString &address)
{
    m_adapterName = name;
    m_localAddress = address;
}

void TunnelProbe::start(const QString &adapterName, const QString &localAddress, const QStringList &dns)
{
    cancel();
    setInterface(adapterName, localAddress);
    m_configuredDns = dns;
    m_dnsAttempted = m_httpsAttempted = m_unverifiedRoute = false;
    m_endpoint = -1;
    awaitInterface(10);
}

void TunnelProbe::awaitInterface(int retries)
{
    m_interface = TunnelNetwork::find(m_adapterName, m_localAddress, m_configuredDns);
    if (m_interface.index && !m_interface.resolvers.isEmpty()) {
        nextEndpoint();
    } else if (retries > 0) {
        const auto generation = m_generation;
        QTimer::singleShot(200, this, [this, generation, retries] {
            if (generation == m_generation)
                awaitInterface(retries - 1);
        });
    } else {
        finish(ServerScan::Outcome::AdapterUnavailable);
    }
}

void TunnelProbe::resetSocket()
{
    ++m_generation;
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}

void TunnelProbe::cancel()
{
    resetSocket();
}

void TunnelProbe::finish(ServerScan::Outcome outcome)
{
    resetSocket();
    emit finished(outcome);
}

void TunnelProbe::nextEndpoint()
{
    if (++m_endpoint == m_endpoints.size()) {
        if (m_unverifiedRoute)
            finish(ServerScan::Outcome::Inconclusive);
        else if (m_httpsAttempted)
            finish(ServerScan::Outcome::HttpsFailed);
        else
            finish(m_dnsAttempted ? ServerScan::Outcome::DnsFailed : ServerScan::Outcome::Inconclusive);
        return;
    }
    m_resolverIndex = 0;
    queryDns();
}

void TunnelProbe::queryDns()
{
    resetSocket();
    if (m_resolverIndex >= qMin(2, m_interface.resolvers.size())) {
        nextEndpoint();
        return;
    }
    m_resolver = m_interface.resolvers.at(m_resolverIndex++);
    auto *dns = new QUdpSocket(this);
    m_socket = dns;
    if (!m_interface.routes(m_resolver) || !m_interface.bind(*dns)) {
        m_unverifiedRoute = true;
        queryDns();
        return;
    }
    const quint16 id = quint16(QRandomGenerator::system()->generate());
    const auto host = m_endpoints[m_endpoint].host;
    const auto generation = m_generation;
    connect(dns, &QUdpSocket::readyRead, this, [this, dns, id, host, generation] {
        while (generation == m_generation && dns->hasPendingDatagrams()) {
            const auto datagram = dns->receiveDatagram(4096);
            if (datagram.senderAddress() != m_resolver || datagram.senderPort() != m_dnsPort)
                continue;
            if (!m_interface.routes(m_resolver)) {
                m_unverifiedRoute = true;
                queryDns();
                return;
            }
            if (TunnelCheckPackets::truncatedDnsReply(datagram.data(), id, host)) {
                queryDnsOverTcp(id, host);
                return;
            }
            if (useDnsReply(datagram.data(), id, host))
                return;
        }
    });
    m_dnsAttempted = true;
    if (dns->writeDatagram(TunnelCheckPackets::dnsQuestion(id, host), m_resolver, m_dnsPort) < 0) {
        queryDns();
        return;
    }
    QTimer::singleShot(2500, this, [this, generation] {
        if (m_generation == generation)
            queryDns();
    });
}

bool TunnelProbe::useDnsReply(const QByteArray &data, quint16 id, const QByteArray &host)
{
    const auto addresses = TunnelCheckPackets::dnsAnswers(data, id, host);
    if (addresses.isEmpty())
        return false;
    m_addresses = addresses.mid(0, 2);
    fetch();
    return true;
}

void TunnelProbe::queryDnsOverTcp(quint16 id, const QByteArray &host)
{
    resetSocket();
    const auto generation = m_generation;
    auto *tcp = new QTcpSocket(this);
    m_socket = tcp;
    if (!m_interface.routes(m_resolver) || !m_interface.bind(*tcp)) {
        m_unverifiedRoute = true;
        queryDns();
        return;
    }
    tcp->setReadBufferSize(65537);
    connect(tcp, &QTcpSocket::connected, this, [this, tcp, id, host, generation] {
        if (generation != m_generation)
            return;
        if (!m_interface.isBound(*tcp) || !m_interface.routes(m_resolver)) {
            m_unverifiedRoute = true;
            queryDns();
            return;
        }
        const auto question = TunnelCheckPackets::dnsQuestion(id, host);
        QByteArray length(2, '\0');
        qToBigEndian(quint16(question.size()), length.data());
        tcp->write(length + question);
    });
    connect(tcp, &QTcpSocket::readyRead, this, [this, tcp, generation, id, host] {
        if (generation != m_generation || tcp->bytesAvailable() < 2)
            return;
        const auto size = qFromBigEndian<quint16>(tcp->peek(2).constData());
        if (tcp->bytesAvailable() < size + 2)
            return;
        tcp->skip(2);
        if (!m_interface.routes(m_resolver)) {
            m_unverifiedRoute = true;
            queryDns();
        } else if (!useDnsReply(tcp->read(size), id, host)) {
            queryDns();
        }
    });
    QTimer::singleShot(2500, this, [this, generation] {
        if (generation == m_generation)
            queryDns();
    });
    tcp->connectToHost(m_resolver, m_dnsPort);
}

void TunnelProbe::fetch()
{
    resetSocket();
    if (m_addresses.isEmpty()) {
        nextEndpoint();
        return;
    }
    const auto address = m_addresses.takeFirst();
    auto *tls = new QSslSocket(this);
    m_socket = tls;
    if (!m_interface.routes(address) || !m_interface.bind(*tls)) {
        m_unverifiedRoute = true;
        fetch();
        return;
    }
    const auto &target = m_endpoints[m_endpoint];
    const auto generation = m_generation;
    struct Reply
    {
        bool verifiedPeer = false;
        QByteArray data;
    };
    auto reply = std::make_shared<Reply>();
    tls->setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls->setReadBufferSize(maxResponse + 1);
    connect(tls, &QSslSocket::encrypted, this, [this, tls, address, target, generation, reply] {
        if (m_generation != generation)
            return;
        if (!m_interface.isBound(*tls) || tls->peerAddress() != address || !m_interface.routes(address)) {
            m_unverifiedRoute = true;
            fetch();
            return;
        }
        reply->verifiedPeer = true;
        tls->write("GET " + target.path + " HTTP/1.0\r\nHost: " + target.host
                   + "\r\nConnection: close\r\nAccept-Encoding: identity\r\n\r\n");
    });
    connect(tls, &QSslSocket::readyRead, this, [this, tls, reply, generation] {
        if (m_generation != generation)
            return;
        reply->data.append(tls->read(maxResponse + 1 - reply->data.size()));
        if (reply->data.size() > maxResponse)
            fetch();
    });
    connect(tls, &QSslSocket::disconnected, this, [this, address, reply, target, generation] {
        if (m_generation != generation)
            return;
        if (!m_interface.routes(address) || !m_interface.routes(m_resolver)) {
            m_unverifiedRoute = true;
        } else if (reply->verifiedPeer && TunnelCheckPackets::completeResponse(reply->data, target.body)) {
            finish(ServerScan::Outcome::Working);
            return;
        }
        fetch();
    });
    connect(tls, &QSslSocket::errorOccurred, this, [this, generation](QAbstractSocket::SocketError error) {
        if (m_generation == generation && error != QAbstractSocket::RemoteHostClosedError)
            fetch();
    });
    QTimer::singleShot(4500, this, [this, generation] {
        if (m_generation == generation)
            fetch();
    });
    m_httpsAttempted = true;
    tls->connectToHostEncrypted(address.toString(), m_httpsPort, QString::fromLatin1(target.host));
}
