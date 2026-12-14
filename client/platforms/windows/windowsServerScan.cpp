#include "windowsServerScan.h"

#include "core/utils/constants/configKeys.h"

WindowsServerScan::WindowsServerScan(ConnectionController *controller, VpnConnection *connection,
                                     SecureServersRepository *servers, SecureAppSettingsRepository *settings)
    : ServerScan(controller)
{
    m_networkTimer.setInterval(750);
    connect(&m_networkTimer, &QTimer::timeout, this, &WindowsServerScan::checkNetwork);
    connect(this, &ServerScan::changed, this, [this] {
        if (running() && !m_networkTimer.isActive())
            m_networkTimer.start();
        else if (!running())
            m_networkTimer.stop();
    });
    connect(controller, &ConnectionController::connectionStateChanged, this,
            [this](Vpn::ConnectionState state) { m_connectionState = state; });
    connect(controller, &ConnectionController::openConnectionRequested, this,
            [this](const QString &, DockerContainer, const QJsonObject &config, quint64) {
                m_connectionState = Vpn::Connecting;
                m_dns = { config.value(configKey::dns1).toString(), config.value(configKey::dns2).toString() };
            });
    connect(connection, &VpnConnection::attemptStateChanged, this,
            [this](quint64 token, const QString &id, Vpn::ConnectionState state, const QString &adapter,
                   const QString &address) {
                if (state == Vpn::Connected) {
                    m_activeServer = id;
                    m_adapter = adapter;
                    connected(token, address);
                } else if (state == Vpn::Error || state == Vpn::Disconnected || state == Vpn::Reconnecting) {
                    connectionFailed(token);
                }
            });
    connect(connection, &VpnConnection::attemptAddressChanged, this,
            [this](quint64 token, const QString &adapter, const QString &address) {
                if (token == m_probeAttempt)
                    m_probe.setInterface(adapter, address);
            });
    connect(this, &ServerScan::startRequested, this, [this, servers] {
        if (m_connectionState != Vpn::Connected && m_connectionState != Vpn::Disconnected
            && m_connectionState != Vpn::Error) {
            unavailable(tr("Wait for the current connection attempt to finish."));
            return;
        }
        m_network = TunnelNetwork::physicalNetwork();
        if (m_network.isEmpty()) {
            unavailable(tr("Could not identify the current network."));
            return;
        }
        QStringList profiles;
        for (const auto &id : servers->orderedServerIds()) {
            const auto kind = servers->serverKind(id);
            if (kind == serverConfigUtils::SelfHostedAdmin || kind == serverConfigUtils::SelfHostedUser)
                profiles.append(id);
        }
        IpcClient::withInterface([this](const QSharedPointer<IpcInterfaceReplica> &service) {
            connect(service.data(), &IpcInterfaceReplica::networkChanged, this, &ServerScan::networkChanged,
                    Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
        });
        begin(profiles, m_connectionState == Vpn::Connected ? m_activeServer : QString());
    });
    connect(this, &ServerScan::openProfile, this, [this, controller, servers](const QString &id, quint64 token) {
        checkNetwork();
        if (!isCurrent(token))
            return;
        if (controller->isConnectionSupported(id) != ErrorCode::NoError) {
            connectionFailed(token);
            return;
        }
        const auto admin = servers->selfHostedAdminConfig(id);
        const auto guest = servers->selfHostedUserConfig(id);
        if ((admin && !admin->containerConfig(admin->defaultContainer).protocolConfig.hasClientConfig())
            || (guest && !guest->containerConfig(guest->defaultContainer).protocolConfig.hasClientConfig())) {
            connectionFailed(token, tr("Client configuration missing. Connect to this profile once to prepare it."));
            return;
        }
        if (controller->openConnection(id, token) != ErrorCode::NoError)
            connectionFailed(token);
    });
    connect(this, &ServerScan::ended, connection, &VpnConnection::endServerChecks, Qt::QueuedConnection);
    connect(this, &ServerScan::stopTunnel, connection, &VpnConnection::stopForServerCheck, Qt::QueuedConnection);
    connect(connection, &VpnConnection::serverCheckStopped, this, [this](quint64 token, bool success) {
        checkNetwork();
        stopped(token, success);
    });
    connect(this, &ServerScan::checkTunnel, this, [this, settings](quint64 token, const QString &address) {
        checkNetwork();
        if (!isCurrent(token))
            return;
        const auto mode = settings->appsRouteMode();
        if (settings->isAppsSplitTunnelingEnabled() && mode != AppsRouteMode::VpnAllApps
            && !settings->vpnApps(mode).isEmpty()) {
            checked(token, Outcome::Inconclusive);
            return;
        }
        m_probeAttempt = token;
        m_probe.start(m_adapter, address, m_dns);
    });
    connect(this, &ServerScan::cancelCheck, &m_probe, &TunnelProbe::cancel);
    connect(&m_probe, &TunnelProbe::finished, this, [this](Outcome outcome) {
        checkNetwork();
        checked(m_probeAttempt, outcome);
    });
}

void WindowsServerScan::checkNetwork()
{
    if (!running())
        return;
    const auto current = TunnelNetwork::physicalNetwork();
    if (current != m_network) {
        m_network = current;
        networkChanged();
    }
}
