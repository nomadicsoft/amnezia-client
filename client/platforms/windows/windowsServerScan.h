#pragma once

#include <QPointer>
#include <QProcess>

#include "core/controllers/connectionController.h"
#include "tunnelProbe.h"

class IpcInterfaceReplica;

class WindowsServerScan : public ServerScan
{
public:
    WindowsServerScan(ConnectionController *controller, VpnConnection *connection, SecureServersRepository *servers,
                      SecureAppSettingsRepository *settings);

private:
    enum class Mode { Foreground, Background, Automatic };
    void startScan(Mode mode);
    void checkBackground(const QString &id, quint64 token);
    void runBackgroundProbe(const QJsonObject &request, const QHostAddress &endpoint, quint32 index, quint64 token,
                            const QSharedPointer<IpcInterfaceReplica> &service, quint64 lease);
    void checkNetwork();
    void updateTimer();
    void cancelBackground();
    bool appSplitActive() const;
    ConnectionController *m_controller;
    SecureServersRepository *m_servers;
    SecureAppSettingsRepository *m_settings;
    QTimer m_networkTimer;
    TunnelProbe m_probe;
    QPointer<QProcess> m_helper;
    quint64 m_probeAttempt = 0;
    quint64 m_activeAttempt = 0;
    bool m_viewing = false;
    bool m_activeUsesWg = false;
    QByteArray m_network;
    QByteArray m_activePeer;
    QString m_openingServer;
    QString m_activeAddress;
    QString m_adapter;
    QStringList m_dns;
    Vpn::ConnectionState m_connectionState = Vpn::Disconnected;
};
