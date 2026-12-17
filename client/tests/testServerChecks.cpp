#include <QFile>
#include <QNetworkDatagram>
#include <QNetworkProxy>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUdpSocket>
#include <QtEndian>
#include <QtTest>
#include <memory>

#include "core/controllers/serverScan.h"
#include "core/network/tunnelCheckPackets.h"
#include "platforms/windows/tunnelProbe.h"

namespace
{
    const QHostAddress resolver("127.0.0.1");
    const QHostAddress destination("127.0.0.2");
    bool tunnelRoute = true;
    int binds = 0;

    QByteArray answer(QByteArray query)
    {
        query[2] = char(0x81);
        query[3] = char(0x80);
        query[7] = 1;
        return query + QByteArray::fromHex("c00c000100010000003c00047f000002");
    }

    struct ScanRun
    {
        ServerScan scan;
        QSignalSpy opens { &scan, &ServerScan::openProfile };
        QSignalSpy stops { &scan, &ServerScan::stopTunnel };
        QSignalSpy probes { &scan, &ServerScan::checkTunnel };

        void acknowledge()
        {
            scan.stopped(stops.last()[0].toULongLong(), true);
        }
        quint64 attempt() const
        {
            return opens.last()[1].toULongLong();
        }
    };

    class HttpsServer : public QTcpServer
    {
    public:
        QSslCertificate certificate;
        QSslKey key;
        QList<QByteArray> requests;
        bool stallFirst = false;

        void incomingConnection(qintptr descriptor) override
        {
            auto *socket = new QSslSocket(this);
            if (!socket->setSocketDescriptor(descriptor)) {
                delete socket;
                return;
            }
            socket->setLocalCertificate(certificate);
            socket->setPrivateKey(key);
            auto buffer = std::make_shared<QByteArray>();
            connect(socket, &QSslSocket::readyRead, this, [this, socket, buffer] {
                buffer->append(socket->readAll());
                if (!buffer->contains("\r\n\r\n"))
                    return;
                requests.append(*buffer);
                const bool first = buffer->contains("Host: one.test\r\n");
                if (first && stallFirst)
                    return;
                const QByteArray body = first ? "captive" : "OK\n";
                socket->write("HTTP/1.0 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
            connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
            socket->startServerEncryption();
        }
    };
}

TunnelNetwork::Interface TunnelNetwork::find(const QString &, const QString &, const QStringList &)
{
    return { 7, 9, resolver, { resolver } };
}

bool TunnelNetwork::Interface::routes(const QHostAddress &target) const
{
    return target == resolver || (target == destination && tunnelRoute);
}

bool TunnelNetwork::Interface::bind(QAbstractSocket &socket) const
{
    ++binds;
    socket.setProxy(QNetworkProxy::NoProxy);
    return socket.bind(source, 0);
}

bool TunnelNetwork::Interface::isBound(const QAbstractSocket &socket) const
{
    return socket.localAddress() == source;
}

class ServerChecksTest : public QObject
{
    Q_OBJECT
private slots:
    void backgroundDoesNotTakeOverConnection()
    {
        ScanRun run;
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        QSignalSpy ended(&run.scan, &ServerScan::ended);
        run.scan.observeNetwork("wifi");
        run.scan.beginBackground({ "active", "candidate" });
        QVERIFY(run.scan.background());
        QCOMPARE(checks.size(), 1);
        const auto first = checks.first()[1].toULongLong();
        run.scan.checked(first, ServerScan::Outcome::Working);
        QTRY_COMPARE(checks.size(), 2);
        const auto second = checks.last()[1].toULongLong();
        run.scan.checked(first, ServerScan::Outcome::Working);
        run.scan.checked(second, ServerScan::Outcome::HttpsFailed);
        QTRY_VERIFY(!run.scan.running());
        QCOMPARE(run.opens.size(), 0);
        QCOMPARE(run.stops.size(), 0);
        QCOMPARE(ended.size(), 0);
        const auto wifi = run.scan.results();
        QVERIFY(wifi.value("active").toString().contains("internet verified"));
        QVERIFY(wifi.value("candidate").toString().contains("HTTPS failed"));
        run.scan.observeNetwork("ethernet");
        QVERIFY(run.scan.results().isEmpty());
        run.scan.observeNetwork("wifi");
        QCOMPARE(run.scan.results(), wifi);
    }

    void cancelBackgroundWithLateResult()
    {
        ScanRun run;
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        run.scan.beginBackground({ "one", "two" });
        const auto first = checks.first()[1].toULongLong();
        run.scan.cancel();
        QVERIFY(!run.scan.running());
        run.scan.beginBackground({ "other" });
        run.scan.checked(first, ServerScan::Outcome::Working);
        QVERIFY(run.scan.running());
        run.scan.networkChanged();
        QVERIFY(!run.scan.running());
        QVERIFY(run.scan.results().value("other").toString().contains("Interrupted"));
        QCOMPARE(run.opens.size(), 0);
        QCOMPARE(run.stops.size(), 0);
        QCOMPARE(checks.size(), 2);
    }

    void automaticRoundsNeverSwitchConnections()
    {
        ScanRun run;
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        QSignalSpy automatic(&run.scan, &ServerScan::automaticCheckRequested);
        connect(&run.scan, &ServerScan::automaticCheckRequested, &run.scan, [&] {
            run.scan.beginBackground({ "first", "second" });
        });
        run.scan.observeNetwork("test-network");
        run.scan.setAutomaticChecks(true);
        run.scan.scheduleAutomaticCheck();
        QTRY_COMPARE_WITH_TIMEOUT(automatic.size(), 1, 5000);
        QCOMPARE(checks.size(), 1);
        auto tick = [&] { QVERIFY(QMetaObject::invokeMethod(&run.scan, "runAutomaticCheck")); };
        tick();
        QCOMPARE(automatic.size(), 1);
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::Working);
        QTRY_COMPARE(checks.size(), 2);
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::DnsFailed);
        QTRY_VERIFY(!run.scan.running());
        tick();
        QCOMPARE(automatic.size(), 2);
        QVERIFY(run.scan.background());
        const auto secondRound = checks.last()[1].toULongLong();
        run.scan.setAutomaticChecks(false);
        QVERIFY(!run.scan.running());
        run.scan.checked(secondRound, ServerScan::Outcome::HttpsFailed);
        tick();
        QCOMPARE(automatic.size(), 2);
        QCOMPARE(run.opens.size(), 0);
        QCOMPARE(run.stops.size(), 0);
        QVERIFY(run.scan.health()["first"].toMap().value("online").toBool());
        QCOMPARE(run.scan.health()["second"].toMap().value("online"), QVariant(false));
    }

    void firstCheckSurvivesRepeatedNotifications()
    {
        ScanRun run;
        run.scan.observeNetwork("wifi");
        connect(&run.scan, &ServerScan::automaticCheckRequested, &run.scan,
                [&] { run.scan.beginBackground({ "saved" }); });
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        QTimer notifications;
        connect(&notifications, &QTimer::timeout, &run.scan, &ServerScan::scheduleAutomaticCheck);
        run.scan.setAutomaticChecks(true);
        notifications.start(250);
        QTRY_COMPARE_WITH_TIMEOUT(checks.size(), 1, 5000);
        notifications.stop();
        run.scan.checked(checks.first()[1].toULongLong(), ServerScan::Outcome::Working);
        QTRY_VERIFY(!run.scan.running());
        QVERIFY(run.scan.health()["saved"].toMap()["online"].toBool());
        QVERIFY(run.opens.isEmpty());
        QVERIFY(run.stops.isEmpty());
    }

    void blockedRoundRecoversWithoutConnecting()
    {
        ScanRun run;
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        bool occupied = true;
        const QString reason = "Another tunnel is active";
        auto tryRound = [&] {
            if (occupied)
                run.scan.unavailable(reason);
            else
                run.scan.beginBackground({ "first", "second" });
        };
        connect(&run.scan, &ServerScan::automaticCheckRequested, &run.scan, tryRound);
        connect(&run.scan, &ServerScan::backgroundStartRequested, &run.scan, tryRound);
        run.scan.observeNetwork("wifi");
        run.scan.setAutomaticChecks(true);
        QVERIFY(QMetaObject::invokeMethod(&run.scan, "runAutomaticCheck"));
        QVERIFY(run.scan.blocked());
        QCOMPARE(run.scan.status(), reason);
        QVERIFY(checks.isEmpty());
        QVERIFY(run.scan.health().isEmpty());

        occupied = false;
        run.scan.startBackground();
        QVERIFY(!run.scan.blocked());
        QCOMPARE(checks.size(), 1);
        run.scan.checked(checks.first()[1].toULongLong(), ServerScan::Outcome::Working);
        QTRY_COMPARE(checks.size(), 2);
        const auto oldToken = checks.last()[1].toULongLong();
        run.scan.unavailable(reason);
        QVERIFY(run.scan.blocked());
        QVERIFY(!run.scan.running());
        run.scan.checked(oldToken, ServerScan::Outcome::DnsFailed);
        QVERIFY(run.scan.health()["first"].toMap()["checkedAt"].toLongLong() > 0);
        QVERIFY(!run.scan.health().contains("second"));

        QVERIFY(QMetaObject::invokeMethod(&run.scan, "runAutomaticCheck"));
        QVERIFY(!run.scan.blocked());
        QCOMPARE(checks.size(), 3);
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::Working);
        QTRY_COMPARE(checks.size(), 4);
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::HttpsFailed);
        QTRY_VERIFY(!run.scan.running());
        QCOMPARE(run.scan.health()["second"].toMap()["online"], QVariant(false));
        QVERIFY(run.opens.isEmpty());
        QVERIFY(run.stops.isEmpty());
    }

    void healthHistoryFollowsTheNetworkAndSurvivesRestart()
    {
        ScanRun run;
        QSignalSpy checks(&run.scan, &ServerScan::checkBackgroundProfile);
        run.scan.observeNetwork("test-wifi");
        run.scan.beginBackground({ "verified", "unreachable", "skipped" });
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::Working);
        QTRY_COMPARE(checks.size(), 2);
        run.scan.backgroundResult(checks.last()[1].toULongLong(), "No handshake", false);
        QTRY_COMPARE(checks.size(), 3);
        run.scan.checked(checks.last()[1].toULongLong(), ServerScan::Outcome::Inconclusive);
        QTRY_VERIFY(!run.scan.running());
        const auto wifi = run.scan.health();
        const auto checkedAt = wifi["verified"].toMap().value("checkedAt").toLongLong();
        QVERIFY(checkedAt > 0 && checkedAt <= QDateTime::currentMSecsSinceEpoch());
        QCOMPARE(wifi["unreachable"].toMap()["online"], QVariant(false));
        QVERIFY(wifi["skipped"].toMap()["checkedAt"].toLongLong() >= checkedAt);
        QVERIFY(!wifi["skipped"].toMap().contains("online"));
        const auto saved = run.scan.healthHistory();
        QVERIFY(!saved.first().toMap()["network"].toString().contains("wifi"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("health.ini");
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.setValue("ServerChecks/history", saved);
            settings.sync();
            QCOMPARE(settings.status(), QSettings::NoError);
        }
        ServerScan restored;
        restored.restoreHealth(QSettings(path, QSettings::IniFormat).value("ServerChecks/history").toList());
        restored.observeNetwork("test-ethernet");
        QVERIFY(restored.health().isEmpty());
        restored.observeNetwork("test-wifi");
        QCOMPARE(restored.health(), wifi);
        restored.observeNetwork({});
        QVERIFY(restored.health().isEmpty());
        restored.forgetProfile("unreachable");
        restored.observeNetwork("test-wifi");
        QVERIFY(!restored.health().contains("unreachable"));
        QSignalSpy attempts(&restored, &ServerScan::checkBackgroundProfile);
        restored.beginBackground({ "verified" });
        restored.checked(attempts.last()[1].toULongLong(), ServerScan::Outcome::Inconclusive);
        QVERIFY(restored.health()["verified"].toMap()["checkedAt"].toLongLong() >= checkedAt);
        QVERIFY(!restored.health()["verified"].toMap().contains("online"));

        auto network = saved.first().toMap();
        auto records = network["servers"].toMap();
        auto expired = records["verified"].toMap();
        expired["checkedAt"] = checkedAt - 31 * 60 * 1000;
        records["verified"] = expired;
        network["servers"] = records;
        restored.restoreHealth({ network });
        QVERIFY(restored.health()["verified"].toMap()["stale"].toBool());
        QVERIFY(!restored.health()["verified"].toMap().contains("online"));
        restored.resetProfiles();
        restored.checked(attempts.last()[1].toULongLong(), ServerScan::Outcome::Working);
        QVERIFY(restored.health().isEmpty());
        QVERIFY(restored.healthHistory().isEmpty());
    }

    void sequenceAndRestore()
    {
        ScanRun run;
        run.scan.begin({ "timeout", "offline", "healthy" }, "original");
        QCOMPARE(run.opens.size(), 0);
        run.acknowledge();
        const auto old = run.attempt();
        QVERIFY(QMetaObject::invokeMethod(&run.scan, "timedOut"));
        QCOMPARE(run.opens.size(), 1);
        run.scan.connected(old, "unused");
        QCOMPARE(run.probes.size(), 0);
        run.acknowledge();
        QCOMPARE(run.opens.last()[0].toString(), "offline");
        run.scan.connected(run.attempt(), "10.0.0.2");
        run.scan.checked(old, ServerScan::Outcome::Working);
        QCOMPARE(run.stops.size(), 2);
        run.scan.checked(run.attempt(), ServerScan::Outcome::HttpsFailed);
        run.acknowledge();
        QCOMPARE(run.opens.last()[0].toString(), "healthy");
        run.scan.connected(run.attempt(), "10.0.0.3");
        run.scan.checked(run.attempt(), ServerScan::Outcome::Working);
        run.acknowledge();
        QCOMPARE(run.opens.last()[0].toString(), "original");
        run.scan.connected(run.attempt(), "10.0.0.4");
        QVERIFY(!run.scan.running());
        QCOMPARE(run.scan.results()["timeout"], "Tunnel connection timed out");
        QCOMPARE(run.scan.results()["offline"], "Connected · HTTPS failed or stalled");
        QCOMPARE(run.scan.results()["healthy"], "Working · internet verified");
    }

    void interruption_data()
    {
        QTest::addColumn<QString>("reason");
        QTest::addColumn<bool>("restore");
        QTest::newRow("cancel") << "cancel" << true;
        QTest::newRow("network changed") << "network" << true;
        QTest::newRow("explicit disconnect") << "disconnect" << false;
    }

    void interruption()
    {
        QFETCH(QString, reason);
        QFETCH(bool, restore);
        ScanRun run;
        run.scan.begin({ "a", "b" }, "original");
        run.acknowledge();
        const auto token = run.attempt();
        run.scan.connected(token, "10.0.0.1");
        if (reason == "cancel")
            run.scan.cancel();
        else if (reason == "network")
            run.scan.networkChanged();
        else
            run.scan.manualDisconnect();
        run.scan.checked(token, ServerScan::Outcome::Working);
        run.acknowledge();
        QCOMPARE(run.opens.size(), restore ? 2 : 1);
        if (restore) {
            QCOMPARE(run.opens.last()[0].toString(), "original");
            run.scan.connectionFailed(run.attempt());
            run.acknowledge();
            QVERIFY(run.scan.status().contains("could not be restored"));
        }
        QVERIFY(!run.scan.running());
        QCOMPARE(run.scan.results()["a"], "Interrupted");
        QCOMPARE(run.scan.results()["b"], "Untested");
    }

    void disconnectFailure()
    {
        ScanRun run;
        run.scan.begin({ "a", "b" }, "original");
        run.scan.stopped(run.stops.last()[0].toULongLong(), false);
        QVERIFY(!run.scan.running());
        QCOMPARE(run.opens.size(), 0);
        QVERIFY(run.scan.status().contains("could not be restored"));
    }

    void explicitDisconnectDuringRestoration()
    {
        ScanRun run;
        run.scan.begin({ "a" }, "original");
        run.acknowledge();
        run.scan.connectionFailed(run.attempt());
        run.acknowledge();
        const auto restoration = run.attempt();
        run.scan.manualDisconnect();
        run.scan.connected(restoration, "10.0.0.1");
        run.acknowledge();
        QCOMPARE(run.opens.size(), 2);
        QVERIFY(!run.scan.running());
        QVERIFY(run.scan.status().contains("Disconnected"));
    }

    void originallyDisconnected()
    {
        ScanRun run;
        run.scan.begin({ "a" }, { });
        run.acknowledge();
        run.scan.connectionFailed(run.attempt());
        run.acknowledge();
        QCOMPARE(run.opens.size(), 1);
        QVERIFY(!run.scan.running());
        QCOMPARE(run.scan.results()["a"], "Could not establish the tunnel");
    }

    void packets()
    {
        const auto query = TunnelCheckPackets::dnsQuestion(65520, "one.test");
        const auto response = answer(query);
        QCOMPARE(TunnelCheckPackets::dnsAnswers(response, 65520, "one.test"), QList<QHostAddress>({ destination }));
        QVERIFY(TunnelCheckPackets::dnsAnswers(response, 1, "one.test").isEmpty());
        QVERIFY(TunnelCheckPackets::dnsAnswers(response, 65520, "two.test").isEmpty());
        for (int i = 0; i < response.size(); ++i)
            QVERIFY(TunnelCheckPackets::dnsAnswers(response.left(i), 65520, "one.test").isEmpty());
        QVERIFY(TunnelCheckPackets::completeResponse("HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nOK\n", "OK\n"));
        QVERIFY(!TunnelCheckPackets::completeResponse("HTTP/1.0 302 Moved\r\n\r\nOK\n", "OK\n"));
        QVERIFY(!TunnelCheckPackets::completeResponse("HTTP/1.0 200 OK\r\nContent-Length: 8\r\n\r\nOK\n", "OK\n"));
        QVERIFY(!TunnelCheckPackets::completeResponse("HTTP/1.0 200 OK\r\n\r\nlogin", "OK\n"));
    }

    void probe_data()
    {
        QTest::addColumn<QString>("scenario");
        for (auto name : { "fallback", "stall", "split route", "dns down", "untrusted TLS", "TCP DNS", "cancelled" })
            QTest::newRow(name) << QString(name);
    }

    void probe()
    {
        QFETCH(QString, scenario);
        tunnelRoute = scenario != "split route";
        binds = 0;
        QUdpSocket dns;
        QVERIFY(dns.bind(resolver, 0));
        int questions = 0;
        connect(&dns, &QUdpSocket::readyRead, this, [&] {
            while (dns.hasPendingDatagrams()) {
                const auto packet = dns.receiveDatagram();
                ++questions;
                if (scenario == "TCP DNS") {
                    auto truncated = packet.data();
                    truncated[2] = char(0x83);
                    dns.writeDatagram(packet.makeReply(truncated));
                } else if (scenario != "dns down") {
                    dns.writeDatagram(packet.makeReply(answer(packet.data())));
                }
            }
        });

        QTcpServer tcpDns;
        int tcpQuestions = 0;
        if (scenario == "TCP DNS") {
            QVERIFY(tcpDns.listen(resolver, dns.localPort()));
            connect(&tcpDns, &QTcpServer::newConnection, this, [&] {
                auto *peer = tcpDns.nextPendingConnection();
                connect(peer, &QTcpSocket::readyRead, peer, [peer, &tcpQuestions] {
                    if (peer->bytesAvailable() < 2)
                        return;
                    const auto size = qFromBigEndian<quint16>(peer->peek(2).constData());
                    if (peer->bytesAvailable() < size + 2)
                        return;
                    peer->skip(2);
                    ++tcpQuestions;
                    const auto data = answer(peer->read(size));
                    QByteArray length(2, '\0');
                    qToBigEndian(quint16(data.size()), length.data());
                    peer->write(length + data);
                });
            });
        }

        HttpsServer https;
        const bool needsTls =
                scenario == "fallback" || scenario == "stall" || scenario == "untrusted TLS" || scenario == "TCP DNS";
        const auto originalTls = QSslConfiguration::defaultConfiguration();
        const auto restoreTls = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(originalTls); });
        QTemporaryDir dir;
        if (needsTls) {
            const auto openssl = QStandardPaths::findExecutable("openssl");
            if (openssl.isEmpty() || !QSslSocket::supportsSsl())
                QSKIP("Local TLS fixture needs openssl and a Qt TLS backend");
            QProcess cert;
            cert.setWorkingDirectory(dir.path());
            cert.start(openssl,
                       { "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=one.test", "-addext",
                         "subjectAltName=DNS:one.test,DNS:two.test", "-keyout", "key.pem", "-out", "cert.pem" });
            QVERIFY(cert.waitForFinished(10000));
            QCOMPARE(cert.exitCode(), 0);
            QFile certFile(dir.filePath("cert.pem")), keyFile(dir.filePath("key.pem"));
            QVERIFY(certFile.open(QIODevice::ReadOnly) && keyFile.open(QIODevice::ReadOnly));
            https.certificate = QSslCertificate(&certFile);
            https.key = QSslKey(&keyFile, QSsl::Rsa);
            if (scenario != "untrusted TLS") {
                auto config = originalTls;
                config.addCaCertificate(https.certificate);
                QSslConfiguration::setDefaultConfiguration(config);
            }
        }
        QVERIFY(https.listen(destination, 0));
        https.stallFirst = scenario == "stall";
        TunnelProbe probe({ { "one.test", "/check", "OK\n" }, { "two.test", "/check", "OK\n" } }, dns.localPort(),
                          https.serverPort());
        QSignalSpy finished(&probe, &TunnelProbe::finished);
        probe.start("test", "10.0.0.1", { });
        if (scenario == "cancelled") {
            probe.cancel();
            QTest::qWait(50);
            QCOMPARE(finished.size(), 0);
            QCOMPARE(https.requests.size(), 0);
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 12000);
        QCOMPARE(questions, 2);
        QCOMPARE(tcpQuestions, scenario == "TCP DNS" ? 2 : 0);
        const auto outcome = finished.first().first().value<ServerScan::Outcome>();
        if (scenario == "split route") {
            QCOMPARE(outcome, ServerScan::Outcome::Inconclusive);
            QCOMPARE(binds, 2);
            QCOMPARE(https.requests.size(), 0);
        } else if (scenario == "dns down") {
            QCOMPARE(outcome, ServerScan::Outcome::DnsFailed);
        } else if (scenario == "untrusted TLS") {
            QCOMPARE(outcome, ServerScan::Outcome::HttpsFailed);
            QCOMPARE(https.requests.size(), 0);
        } else {
            QCOMPARE(outcome, ServerScan::Outcome::Working);
            QCOMPARE(https.requests.size(), 2);
        }
    }
};

QTEST_GUILESS_MAIN(ServerChecksTest)
#include "testServerChecks.moc"
