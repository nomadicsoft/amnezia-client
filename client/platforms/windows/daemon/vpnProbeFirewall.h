#pragma once

#include <winsock2.h>

#include <fwpmu.h>
#include <ws2tcpip.h>

#include <QHash>
#include <QHostAddress>
#include <QObject>

class VpnProbeFirewall : public QObject
{
public:
    explicit VpnProbeFirewall(QString executable, QObject *parent = nullptr);
    ~VpnProbeFirewall() override;

    quint64 open(const QHostAddress &endpoint, quint16 port, quint32 interfaceIndex, const GUID &sublayer,
                 bool strictKillSwitch);
    bool close(quint64 token);
    bool clear();

private:
    friend class VpnProbeFirewallTest;
    struct Lease
    {
        HANDLE engine;
        QList<quint64> filters;
    };
    QString m_executable;
    QHash<quint64, Lease> m_leases;
};
