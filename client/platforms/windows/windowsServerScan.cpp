#include "windowsServerScan.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>

#include "core/utils/constants/configKeys.h"
#include "core/utils/constants/protocolConstants.h"

namespace
{
    QJsonObject protocolConfig(const QJsonObject &config)
    {
        return config.value(config.value(configKey::vpnProto).toString() + "_config_data").toObject();
    }

    QStringList resolvers(const QJsonObject &config)
    {
        const auto first = config.value(configKey::dns1).toString();
        if (first == protocols::dns::amneziaDnsIp)
            return { first };
        return { first, config.value(configKey::dns2).toString() };
    }

    QJsonArray allowedIps(const QJsonObject &data)
    {
        const auto value = data.value(configKey::allowedIps);
        if (value.isArray())
            return value.toArray();
        QString ips = value.toString();
        if (value.isUndefined()) {
            for (const auto &line : data.value(configKey::config).toString().split('\n')) {
                if (line.section('=', 0, 0).trimmed() == "AllowedIPs") {
                    ips = line.section('=', 1).trimmed();
                    break;
                }
            }
        }
        QJsonArray result;
        for (const auto &ip : ips.split(',', Qt::SkipEmptyParts))
            result.append(ip.trimmed());
        return result;
    }

    QByteArray peerKey(const QJsonObject &data)
    {
        const auto key = QByteArray::fromBase64(data.value(configKey::serverPubKey).toString().toLatin1(),
                                                QByteArray::AbortOnBase64DecodingErrors);
        return key.size() == 32 ? key : QByteArray();
    }
}

WindowsServerScan::WindowsServerScan(ConnectionController *controller, VpnConnection *connection,
                                     SecureServersRepository *servers, SecureAppSettingsRepository *settings)
    : ServerScan(controller), m_controller(controller), m_servers(servers), m_settings(settings)
{
    connect(&m_networkTimer, &QTimer::timeout, this, &WindowsServerScan::checkNetwork);
    connect(this, &ServerScan::changed, this, &WindowsServerScan::updateTimer);
    connect(this, &ServerScan::automaticChecksChanged, this, &WindowsServerScan::updateTimer);
    connect(servers, &SecureServersRepository::serverAdded, this, &ServerScan::scheduleAutomaticCheck);
    connect(servers, &SecureServersRepository::serverEdited, this, &ServerScan::forgetProfile);
    connect(servers, &SecureServersRepository::serverRemoved, this, &ServerScan::forgetProfile);
    connect(servers, &SecureServersRepository::serversReset, this, &ServerScan::resetProfiles);
    connect(settings, &SecureAppSettingsRepository::settingsCleared, this, [this] { setAutomaticChecks(true); });
    connect(this, &ServerScan::viewingResults, this, [this](bool visible) {
        m_viewing = visible;
        if (visible)
            checkNetwork();
        updateTimer();
    });
    connect(controller, &ConnectionController::connectionStateChanged, this, [this](Vpn::ConnectionState state) {
        if (state == m_connectionState)
            return;
        cancelBackground();
        m_connectionState = state;
        if (!running() && (state == Vpn::Connected || state == Vpn::Disconnected || state == Vpn::Error))
            scheduleAutomaticCheck();
    });
    connect(controller, &ConnectionController::closeConnectionRequested, this, &WindowsServerScan::cancelBackground);
    connect(controller, &ConnectionController::killSwitchModeChangedRequested, this,
            &WindowsServerScan::cancelBackground);
    connect(controller, &ConnectionController::openConnectionRequested, this,
            [this](const QString &id, DockerContainer container, const QJsonObject &config, quint64) {
                cancelBackground();
                m_connectionState = Vpn::Connecting;
                m_openingServer = id;
                m_activeUsesWg = ContainerUtils::isAwgContainer(container) || container == DockerContainer::WireGuard;
                m_activePeer = peerKey(protocolConfig(config));
                m_dns = resolvers(config);
            });
    connect(connection, &VpnConnection::attemptStateChanged, this,
            [this](quint64 token, const QString &id, Vpn::ConnectionState state, const QString &adapter,
                   const QString &address) {
                if (state == Vpn::Connected) {
                    if (id != m_openingServer) {
                        m_activeUsesWg = true;
                        m_activePeer.clear();
                        m_dns.clear();
                    }
                    m_activeServer = id;
                    m_activeAttempt = token;
                    m_activeAddress = address;
                    m_adapter = adapter;
                    connected(token, address);
                } else if (state == Vpn::Error || state == Vpn::Disconnected || state == Vpn::Reconnecting) {
                    cancelBackground();
                    connectionFailed(token);
                }
            });
    connect(connection, &VpnConnection::attemptAddressChanged, this,
            [this](quint64 token, const QString &adapter, const QString &address) {
                if (token == m_activeAttempt) {
                    m_activeAddress = address;
                    m_adapter = adapter;
                }
                if (token == m_probeAttempt || (background() && token == m_activeAttempt))
                    m_probe.setInterface(adapter, address);
            });
    connect(this, &ServerScan::startRequested, this, [this] { startScan(Mode::Foreground); });
    connect(this, &ServerScan::backgroundStartRequested, this, [this] { startScan(Mode::Background); });
    connect(this, &ServerScan::automaticCheckRequested, this, [this] { startScan(Mode::Automatic); });
    connect(this, &ServerScan::checkBackgroundProfile, this, &WindowsServerScan::checkBackground);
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
    connect(this, &ServerScan::checkTunnel, this, [this](quint64 token, const QString &address) {
        checkNetwork();
        if (!isCurrent(token))
            return;
        if (appSplitActive()) {
            checked(token, Outcome::Inconclusive);
            return;
        }
        m_probeAttempt = token;
        m_probe.start(m_adapter, address, m_dns);
    });
    connect(this, &ServerScan::cancelCheck, this, [this] {
        m_probe.cancel();
        if (m_helper)
            m_helper->kill();
    });
    connect(&m_probe, &TunnelProbe::finished, this, [this](Outcome outcome) {
        checkNetwork();
        checked(m_probeAttempt, outcome);
    });
}

void WindowsServerScan::startScan(Mode mode)
{
    checkNetwork();
    const bool inBackground = mode != Mode::Foreground;
    if (TunnelNetwork::stockTunnelActive()) {
        unavailable(mode == Mode::Automatic ? tr("AmneziaVPN is using a tunnel.")
                                           : tr("Disconnect AmneziaVPN before checking these servers."));
        return;
    }
    const bool canCheckAfterError = m_connectionState == Vpn::Error && (!inBackground || !m_openingServer.isEmpty());
    if (m_connectionState != Vpn::Connected && m_connectionState != Vpn::Disconnected && !canCheckAfterError) {
        unavailable(tr("Wait for the current connection attempt to finish."));
        return;
    }
    if (m_network.isEmpty()) {
        unavailable(tr("Could not identify the ISP interface for this server"));
        return;
    }
    if (m_connectionState == Vpn::Connected && m_activeServer.isEmpty()) {
        unavailable(tr("Could not identify the current connection."));
        return;
    }
    QStringList profiles;
    for (const auto &id : m_servers->orderedServerIds()) {
        const auto kind = m_servers->serverKind(id);
        const bool selfHosted = kind == serverConfigUtils::SelfHostedAdmin || kind == serverConfigUtils::SelfHostedUser;
        if (!selfHosted && !(inBackground && kind == serverConfigUtils::Native))
            continue;
        if (mode == Mode::Automatic || kind == serverConfigUtils::Native) {
            DockerContainer container = DockerContainer::None;
            if (m_controller->defaultContainerForServer(id, container) != ErrorCode::NoError
                || !ContainerUtils::isAwgContainer(container))
                continue;
        }
        profiles.append(id);
    }
    if (profiles.isEmpty() && mode == Mode::Automatic) {
        unavailable(tr("Background check requires a saved AmneziaWG profile"));
        return;
    }
    if (inBackground) {
        beginBackground(profiles);
    } else {
        IpcClient::withInterface([this](const QSharedPointer<IpcInterfaceReplica> &service) {
            connect(service.data(), &IpcInterfaceReplica::networkChanged, this, &ServerScan::networkChanged,
                    Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
        });
        begin(profiles, m_connectionState == Vpn::Connected ? m_activeServer : QString());
    }
}

bool WindowsServerScan::appSplitActive() const
{
    const auto mode = m_settings->appsRouteMode();
    return m_settings->isAppsSplitTunnelingEnabled() && mode != AppsRouteMode::VpnAllApps
            && !m_settings->vpnApps(mode).isEmpty();
}

bool WindowsServerScan::splitActive() const
{
    const auto mode = m_settings->routeMode();
    return appSplitActive()
            || (m_settings->isSitesSplitTunnelingEnabled() && mode != RouteMode::VpnAllSites
                && !m_settings->vpnSites(mode).isEmpty());
}

void WindowsServerScan::cancelBackground()
{
    if (background())
        cancel();
}

void WindowsServerScan::checkBackground(const QString &id, quint64 token)
{
    checkNetwork();
    if (!isCurrent(token))
        return;
    if (m_connectionState == Vpn::Connected && id == m_activeServer) {
        if (splitActive())
            backgroundResult(token, tr("Background check unavailable with these split-tunneling rules"));
        else
            emit checkTunnel(token, m_activeAddress);
        return;
    }
    if (m_settings->isStrictKillSwitchEnabled()) {
        backgroundResult(token, tr("Background check unavailable while the strict kill switch is enabled"));
        return;
    }

    DockerContainer container;
    QJsonObject config;
    if (m_controller->prepareConnection(id, config, container) != ErrorCode::NoError
        || !ContainerUtils::isAwgContainer(container)) {
        backgroundResult(token, tr("Background check requires a saved AmneziaWG profile"));
        return;
    }
    const auto data = protocolConfig(config);
    const auto peer = peerKey(data);
    if (peer.isEmpty() || data.value(configKey::clientPrivKey).toString().isEmpty()) {
        backgroundResult(token, tr("Client configuration missing. Connect to this profile once to prepare it."));
        return;
    }
    // A second handshake to the same peer could move the active session's return traffic.
    const bool protectPeer = (m_connectionState == Vpn::Connected || m_connectionState == Vpn::Error) && m_activeUsesWg;
    if (protectPeer && (m_activePeer.isEmpty() || m_activePeer == peer)) {
        backgroundResult(token, tr("Skipped to protect the active WireGuard peer"));
        return;
    }
    QHostAddress endpoint(data.value(configKey::hostName).toString());
    if (endpoint.protocol() != QAbstractSocket::IPv4Protocol) {
        backgroundResult(token, tr("Background check requires a numeric IPv4 server address"));
        return;
    }
    const auto index = TunnelNetwork::physicalInterface(endpoint);
    if (!index) {
        backgroundResult(token, tr("Could not identify the ISP interface for this server"));
        return;
    }
    if (m_helper) {
        connect(m_helper, &QObject::destroyed, this, [this, id, token] {
            if (isCurrent(token))
                checkBackground(id, token);
        });
        return;
    }
    QJsonObject options;
    for (const auto &key : configKey::awgProtocolKeys()) {
        const auto value = data.value(key).toVariant().toString();
        if (!value.isEmpty())
            options.insert(key, value);
    }
    const auto ips = allowedIps(data);
    if (!ips.contains("0.0.0.0/0")) {
        backgroundResult(token, tr("Background check requires an IPv4 full-tunnel profile"));
        return;
    }
    const QJsonObject request {
        { "interface", qint64(index) },
        { "endpoint", endpoint.toString() + ":" + data.value(configKey::port).toVariant().toString() },
        { "address", data.value(configKey::clientIp).toString().section('/', 0, 0) },
        { "dns", QJsonArray::fromStringList(resolvers(config)) },
        { "mtu", data.value(configKey::mtu).toVariant().toInt() },
        { "privateKey", data.value(configKey::clientPrivKey) },
        { "publicKey", data.value(configKey::serverPubKey) },
        { "psk", data.value(configKey::pskKey) },
        { "allowedIPs", ips },
        { "options", options },
    };
    auto *process = new QProcess(this);
    m_helper = process;
    auto complete = [this, token, process, endpoint, index] {
        const QByteArray result = process->readAllStandardOutput().trimmed();
        process->deleteLater();
        checkNetwork();
        if (!isCurrent(token))
            return;
        if (TunnelNetwork::physicalInterface(endpoint) != index) {
            networkChanged();
            return;
        }
        if (m_settings->isStrictKillSwitchEnabled()) {
            backgroundResult(token, tr("Background check interrupted by a connection settings change"));
            return;
        }
        if (process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0) {
            if (result == "working")
                return checked(token, Outcome::Working);
            if (result == "dns_failed")
                return checked(token, Outcome::DnsFailed);
            if (result == "https_failed")
                return checked(token, Outcome::HttpsFailed);
            if (result == "no_handshake") {
                if (m_settings->isKillSwitchEnabled() && m_connectionState != Vpn::Disconnected)
                    return backgroundResult(token, tr("No handshake · the kill switch may block background checks"));
                return backgroundResult(token, tr("Could not establish the tunnel"), false);
            }
        }
        backgroundResult(token, tr("Background check unavailable for this profile"));
    };
    connect(process, &QProcess::finished, this, complete);
    connect(process, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete();
    });
    process->setStandardErrorFile(QProcess::nullDevice());
    process->start(QCoreApplication::applicationDirPath() + "/amneziawg-probe.exe", { });
    process->write(QJsonDocument(request).toJson(QJsonDocument::Compact));
    process->closeWriteChannel();
}

void WindowsServerScan::checkNetwork()
{
    m_network = TunnelNetwork::physicalNetwork();
    observeNetwork(m_network);
    if (background() && TunnelNetwork::stockTunnelActive())
        unavailable(tr("AmneziaVPN is using a tunnel."));
}

void WindowsServerScan::updateTimer()
{
    if (running() || m_viewing || automaticChecks()) {
        const int interval = running() ? 750 : (m_viewing ? 3000 : 30000);
        if (!m_networkTimer.isActive() || m_networkTimer.interval() != interval)
            m_networkTimer.start(interval);
    } else {
        m_networkTimer.stop();
    }
}
