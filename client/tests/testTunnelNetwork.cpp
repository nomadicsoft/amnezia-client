#include <QNetworkInterface>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QtTest>

#include "platforms/windows/tunnelNetwork.h"

class TunnelNetworkTest : public QObject
{
    Q_OBJECT
private:
    TunnelNetwork::Interface m_interface;

private slots:
    void initTestCase()
    {
        for (const auto &adapter : QNetworkInterface::allInterfaces()) {
            if (!adapter.flags().testFlag(QNetworkInterface::IsLoopBack)
                || !adapter.flags().testFlag(QNetworkInterface::IsUp))
                continue;
            for (const auto &entry : adapter.addressEntries()) {
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.ip().isLoopback()) {
                    m_interface.index = adapter.index();
                    m_interface.source = entry.ip();
                    break;
                }
            }
            if (m_interface.index)
                break;
        }
        QVERIFY2(m_interface.index, "An active IPv4 loopback adapter is required");
    }

    void udpBindingUsesWindowsInterfaceIndex()
    {
        QUdpSocket socket;
        QVERIFY(m_interface.bind(socket));
        QVERIFY(m_interface.isBound(socket));

        auto other = m_interface;
        ++other.index;
        QVERIFY(!other.isBound(socket));
        other = m_interface;
        other.source = QHostAddress("192.0.2.1");
        QVERIFY(!other.isBound(socket));
    }

    void tcpBindingSurvivesConnection()
    {
        QTcpServer server;
        QVERIFY(server.listen(m_interface.source, 0));
        QTcpSocket socket;
        QVERIFY(m_interface.bind(socket));
        QVERIFY(m_interface.isBound(socket));
        socket.connectToHost(m_interface.source, server.serverPort());
        QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
        QVERIFY(m_interface.isBound(socket));
    }

    void tlsSocketBindingUsesWindowsInterfaceIndex()
    {
        QSslSocket socket;
        QVERIFY(m_interface.bind(socket));
        QVERIFY(m_interface.isBound(socket));
    }
};

QTEST_GUILESS_MAIN(TunnelNetworkTest)
#include "testTunnelNetwork.moc"
