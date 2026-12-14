#pragma once

#include "core/controllers/connectionController.h"
#include "tunnelProbe.h"

class WindowsServerScan : public ServerScan
{
public:
    WindowsServerScan(ConnectionController *controller, VpnConnection *connection, SecureServersRepository *servers,
                      SecureAppSettingsRepository *settings);

private:
    void checkNetwork();
    QTimer m_networkTimer;
    TunnelProbe m_probe;
    quint64 m_probeAttempt = 0;
    QByteArray m_network;
    QString m_activeServer;
    QString m_adapter;
    QStringList m_dns;
    Vpn::ConnectionState m_connectionState = Vpn::Disconnected;
};
