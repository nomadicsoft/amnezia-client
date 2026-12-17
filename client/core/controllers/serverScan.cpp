#include "serverScan.h"

#include <QCryptographicHash>
#include <QDateTime>

namespace
{
    constexpr int checkIntervalMs = 15 * 60 * 1000;
    constexpr int settleMs = 3000;
    constexpr int retryMs = 60 * 1000;
    constexpr int rememberedNetworks = 8;
}

ServerScan::ServerScan(QObject *parent) : QObject(parent)
{
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, &ServerScan::timedOut);
    m_automaticTimer.setSingleShot(true);
    connect(&m_automaticTimer, &QTimer::timeout, this, &ServerScan::runAutomaticCheck);
}

void ServerScan::setAutomaticChecks(bool enabled)
{
    if (m_automaticChecks == enabled)
        return;
    m_automaticChecks = enabled;
    m_checkAgain = false;
    if (enabled) {
        scheduleAutomaticCheck();
    } else {
        m_automaticTimer.stop();
        if (m_automaticRun && background())
            cancel();
    }
    emit automaticChecksChanged();
}

void ServerScan::scheduleAutomaticCheck()
{
    if (!m_automaticChecks)
        return;
    if (running())
        m_checkAgain = true;
    else if (!m_automaticTimer.isActive() || m_automaticTimer.remainingTime() > settleMs)
        m_automaticTimer.start(settleMs);
}

void ServerScan::runAutomaticCheck()
{
    if (!m_automaticChecks || running())
        return;
    m_automaticRun = true;
    emit automaticCheckRequested();
    if (!running()) {
        m_automaticRun = false;
        if (m_automaticChecks)
            m_automaticTimer.start(retryMs);
    }
}

int ServerScan::historyIndex() const
{
    if (m_networkId.isEmpty())
        return -1;
    for (int i = 0; i < m_healthHistory.size(); ++i) {
        if (m_healthHistory.at(i).toMap().value("network").toString() == m_networkId)
            return i;
    }
    return -1;
}

void ServerScan::restoreHealth(const QVariantList &history)
{
    m_healthHistory = history.mid(0, rememberedNetworks);
    refreshHealth();
}

void ServerScan::refreshHealth()
{
    const auto index = historyIndex();
    auto visible = index < 0 ? QVariantMap() : m_healthHistory.at(index).toMap().value("servers").toMap();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = visible.begin(); it != visible.end(); ++it) {
        auto entry = it.value().toMap();
        const qint64 age = now - entry.value("checkedAt").toLongLong();
        if (entry.contains("online") && (age < 0 || age >= 2 * checkIntervalMs)) {
            entry.remove("online");
            entry.insert("stale", true);
            it.value() = entry;
        }
    }
    if (m_health != visible) {
        m_health = visible;
        emit healthChanged();
    }
}

void ServerScan::recordHealth(const QString &id, std::optional<bool> online, bool attempted)
{
    if (m_networkId.isEmpty())
        return;
    const auto index = historyIndex();
    auto servers = index < 0 ? QVariantMap() : m_healthHistory.at(index).toMap().value("servers").toMap();
    auto entry = servers.value(id).toMap();
    if (online.has_value()) {
        entry = { { "online", *online }, { "checkedAt", QDateTime::currentMSecsSinceEpoch() } };
    } else {
        if (!attempted && entry.value("unavailable").toBool())
            return;
        entry.remove("online");
        if (attempted)
            entry.insert("checkedAt", QDateTime::currentMSecsSinceEpoch());
        entry.insert("unavailable", true);
    }
    servers.insert(id, entry);
    if (index >= 0)
        m_healthHistory.removeAt(index);
    m_healthHistory.prepend(QVariantMap { { "network", m_networkId }, { "servers", servers } });
    if (m_healthHistory.size() > rememberedNetworks)
        m_healthHistory.removeLast();
    refreshHealth();
    emit healthHistoryChanged();
}

void ServerScan::forgetProfile(const QString &id)
{
    if (background() && m_profiles.contains(id))
        cancel();
    bool removed = false;
    for (auto &network : m_healthHistory) {
        auto item = network.toMap();
        auto servers = item.value("servers").toMap();
        if (servers.remove(id)) {
            item.insert("servers", servers);
            network = item;
            removed = true;
        }
    }
    for (const auto &key : m_networkResults.keys())
        m_networkResults.object(key)->remove(id);
    if (m_results.remove(id))
        emit changed();
    if (removed) {
        refreshHealth();
        emit healthHistoryChanged();
    }
    scheduleAutomaticCheck();
}

void ServerScan::resetProfiles()
{
    if (background())
        cancel();
    m_networkResults.clear();
    m_results.clear();
    restoreHealth({});
    m_blocked = false;
    m_status.clear();
    emit healthHistoryChanged();
    emit changed();
    scheduleAutomaticCheck();
}

void ServerScan::start()
{
    if (!running())
        emit startRequested();
}

void ServerScan::startBackground()
{
    if (!running())
        emit backgroundStartRequested();
}

void ServerScan::unavailable(const QString &reason)
{
    if (background())
        interrupt(reason);
    else
        m_results.clear();
    m_blocked = true;
    m_status = reason;
    if (m_automaticChecks && !running())
        m_automaticTimer.start(retryMs);
    emit changed();
}

bool ServerScan::prepare(const QStringList &profiles)
{
    if (running())
        return false;
    m_profiles = profiles;
    m_results.clear();
    if (profiles.isEmpty()) {
        unavailable(tr("No saved self-hosted servers to check."));
        return false;
    }
    m_automaticTimer.stop();
    m_blocked = false;
    m_checkAgain = false;
    for (const auto &profile : profiles)
        m_results.insert(profile, tr("Untested"));
    m_index = -1;
    m_reason.clear();
    return true;
}

void ServerScan::begin(const QStringList &profiles, const QString &previousConnection)
{
    if (!prepare(profiles))
        return;
    m_restoreId = previousConnection;
    m_status = tr("Starting server checks…");
    stop();
}

void ServerScan::beginBackground(const QStringList &profiles)
{
    if (!prepare(profiles))
        return;
    m_phase = Phase::BackgroundNext;
    nextBackground();
}

void ServerScan::nextBackground()
{
    if (m_phase != Phase::BackgroundNext)
        return;
    if (++m_index == m_profiles.size()) {
        m_reason = tr("Background checks complete.");
        finish();
        return;
    }
    m_phase = Phase::Background;
    const auto token = ++m_token;
    m_status = tr("Checking server %1 of %2 in the background…").arg(m_index + 1).arg(m_profiles.size());
    m_results[m_profiles.at(m_index)] = tr("Checking…");
    m_deadline.start(22000);
    emit changed();
    if (isCurrent(token))
        emit checkBackgroundProfile(m_profiles.at(m_index), token);
}

void ServerScan::backgroundResult(quint64 token, const QString &result, std::optional<bool> online, bool attempted)
{
    if (m_phase != Phase::Background || token != m_token)
        return;
    m_deadline.stop();
    const auto id = m_profiles.at(m_index);
    recordHealth(id, online, attempted);
    m_results[id] = result;
    if (!m_networkKey.isEmpty()) {
        if (!m_networkResults.contains(m_networkKey))
            m_networkResults.insert(m_networkKey, new QVariantMap);
        m_networkResults.object(m_networkKey)->insert(id, m_results[id]);
    }
    m_phase = Phase::BackgroundNext;
    emit cancelCheck();
    emit changed();
    QTimer::singleShot(0, this, [this, token] {
        if (isCurrent(token))
            nextBackground();
    });
}

void ServerScan::observeNetwork(const QByteArray &network)
{
    if (network == m_networkKey) {
        refreshHealth();
        return;
    }
    const bool interrupted = running();
    networkChanged();
    m_blocked = false;
    m_networkKey = network;
    m_networkId = network.isEmpty() ? QString()
                                    : QString::fromLatin1(QCryptographicHash::hash(network, QCryptographicHash::Sha256).toHex());
    refreshHealth();
    scheduleAutomaticCheck();
    if (!running()) {
        const auto saved = m_networkResults.object(network);
        m_results = saved ? *saved : QVariantMap();
        if (!interrupted)
            m_status.clear();
        emit changed();
    }
}

void ServerScan::stop()
{
    m_phase = Phase::Stopping;
    ++m_token;
    m_deadline.start(15000);
    emit cancelCheck();
    emit changed();
    emit stopTunnel(m_token);
}

void ServerScan::stopped(quint64 token, bool success)
{
    if (token != m_token || m_phase != Phase::Stopping)
        return;
    if (!success) {
        m_reason = tr("Could not confirm disconnection. Checks stopped.");
        if (!m_restoreId.isEmpty())
            m_reason += " " + tr("The previous connection could not be restored.");
        finish();
        return;
    }
    if (m_reason.isEmpty() && ++m_index < m_profiles.size()) {
        m_status = tr("Checking server %1 of %2…").arg(m_index + 1).arg(m_profiles.size());
        m_results[m_profiles.at(m_index)] = tr("Connecting…");
        open(m_profiles.at(m_index), Phase::Connecting);
        return;
    }
    if (m_reason.isEmpty())
        m_reason = tr("Server checks complete.");
    if (m_restoreId.isEmpty()) {
        finish();
        return;
    }
    m_status = tr("Restoring previous connection…");
    open(m_restoreId, Phase::Restoring);
}

void ServerScan::open(const QString &profile, Phase phase)
{
    m_phase = phase;
    ++m_token;
    m_deadline.start(25000);
    emit changed();
    emit openProfile(profile, m_token);
}

void ServerScan::connected(quint64 token, const QString &address)
{
    if (token != m_token)
        return;
    if (m_phase == Phase::Restoring) {
        finish();
    } else if (m_phase == Phase::Connecting) {
        m_phase = Phase::Checking;
        m_deadline.stop();
        m_results[m_profiles.at(m_index)] = tr("Connected · checking internet…");
        emit changed();
        emit checkTunnel(token, address);
    }
}

void ServerScan::record(const QString &result)
{
    m_results[m_profiles.at(m_index)] = result;
    stop();
}

void ServerScan::checked(quint64 token, Outcome outcome)
{
    if (token != m_token || (m_phase != Phase::Checking && m_phase != Phase::Background))
        return;
    QString result;
    switch (outcome) {
    case Outcome::Working: result = tr("Working · internet verified"); break;
    case Outcome::DnsFailed: result = tr("Connected · DNS failed"); break;
    case Outcome::HttpsFailed: result = tr("Connected · HTTPS failed or stalled"); break;
    case Outcome::Inconclusive: result = tr("VPN connected · internet check could not use the tunnel route"); break;
    case Outcome::AdapterUnavailable:
        result = tr("VPN connected · the tunnel adapter or its DNS is unavailable");
        break;
    case Outcome::AppSplit: result = tr("VPN connected · app split tunneling limits this check"); break;
    }
    std::optional<bool> online;
    if (outcome == Outcome::Working || outcome == Outcome::DnsFailed || outcome == Outcome::HttpsFailed)
        online = outcome == Outcome::Working;
    if (background()) {
        backgroundResult(token, result, online, outcome != Outcome::AppSplit);
    } else {
        recordHealth(m_profiles.at(m_index), online, outcome != Outcome::AppSplit);
        record(result);
    }
}

void ServerScan::connectionFailed(quint64 token, const QString &reason)
{
    if (token != m_token)
        return;
    if (m_phase == Phase::Restoring) {
        m_restoreId.clear();
        m_reason += " " + tr("The previous connection could not be restored.");
        stop();
    } else if (m_phase == Phase::Connecting) {
        record(reason.isEmpty() ? tr("Could not establish the tunnel") : reason);
    } else if (m_phase == Phase::Checking) {
        record(tr("Tunnel disconnected during the check"));
    }
}

void ServerScan::timedOut()
{
    if (m_phase == Phase::Background)
        backgroundResult(m_token, tr("Background check timed out"), std::nullopt, true);
    else if (m_phase == Phase::Connecting)
        record(tr("Tunnel connection timed out"));
    else if (m_phase == Phase::Restoring)
        connectionFailed(m_token);
    else if (m_phase == Phase::Stopping)
        stopped(m_token, false);
}

void ServerScan::interrupt(const QString &reason)
{
    if (!running())
        return;
    if (m_phase == Phase::Background || m_phase == Phase::Connecting || m_phase == Phase::Checking)
        m_results[m_profiles.at(m_index)] = tr("Interrupted");
    m_reason = reason;
    m_status = reason;
    if (background()) {
        ++m_token;
        emit cancelCheck();
        finish();
    } else if (m_phase != Phase::Stopping)
        stop();
    else
        emit changed();
}

void ServerScan::cancel()
{
    if (m_reason.isEmpty()) {
        m_checkAgain = false;
        interrupt(tr("Server checks cancelled."));
    }
}

void ServerScan::networkChanged()
{
    if (m_reason.isEmpty())
        interrupt(tr("Network changed. Server checks stopped."));
}

void ServerScan::manualDisconnect()
{
    m_restoreId.clear();
    interrupt(tr("Server checks stopped. Disconnected."));
}

void ServerScan::finish()
{
    m_deadline.stop();
    const bool foreground = !background();
    m_phase = Phase::Idle;
    m_status = m_reason;
    m_automaticRun = false;
    if (m_automaticChecks)
        m_automaticTimer.start(m_checkAgain ? settleMs : checkIntervalMs);
    m_checkAgain = false;
    if (foreground)
        emit ended();
    emit changed();
}
