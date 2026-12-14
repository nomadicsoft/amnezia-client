#pragma once

#include "core/controllers/serverScan.h"
#include "tunnelNetwork.h"

class TunnelProbe : public QObject
{
    Q_OBJECT
public:
    struct Endpoint
    {
        QByteArray host;
        QByteArray path;
        QByteArray body;
    };
    explicit TunnelProbe(QObject *parent = nullptr);
    TunnelProbe(QList<Endpoint> endpoints, quint16 dnsPort, quint16 httpsPort, QObject *parent = nullptr);
    void start(const QString &adapterName, const QString &localAddress, const QStringList &dns);
    void cancel();
    void setInterface(const QString &name, const QString &address);

signals:
    void finished(ServerScan::Outcome outcome);

private:
    void awaitInterface(int retries);
    void nextEndpoint();
    void queryDns();
    void queryDnsOverTcp(quint16 id, const QByteArray &host);
    bool useDnsReply(const QByteArray &data, quint16 id, const QByteArray &host);
    void fetch();
    void resetSocket();
    void finish(ServerScan::Outcome outcome);

    const QList<Endpoint> m_endpoints;
    const quint16 m_dnsPort;
    const quint16 m_httpsPort;
    TunnelNetwork::Interface m_interface;
    QString m_adapterName;
    QString m_localAddress;
    QStringList m_configuredDns;
    QAbstractSocket *m_socket = nullptr;
    quint64 m_generation = 0;
    int m_endpoint = -1;
    int m_resolverIndex = 0;
    QList<QHostAddress> m_addresses;
    QHostAddress m_resolver;
    bool m_dnsAttempted = false;
    bool m_httpsAttempted = false;
    bool m_unverifiedRoute = false;
};
