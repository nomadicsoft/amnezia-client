#include "serverScan.h"

#include <QDateTime>
#include <QLocale>

ServerScan::ServerScan(QObject *parent) : QObject(parent)
{
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, &ServerScan::timedOut);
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
    m_results.clear();
    m_status = reason;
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

void ServerScan::backgroundResult(quint64 token, const QString &result)
{
    if (m_phase != Phase::Background || token != m_token)
        return;
    m_deadline.stop();
    const auto id = m_profiles.at(m_index);
    const auto when = QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat);
    m_results[id] = tr("%1 · %2").arg(result, when);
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
    if (network == m_networkKey)
        return;
    const bool interrupted = running();
    networkChanged();
    m_networkKey = network;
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
    case Outcome::Inconclusive: result = tr("Inconclusive · could not verify the tunnel route"); break;
    }
    if (background())
        backgroundResult(token, result);
    else
        record(result);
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
        backgroundResult(m_token, tr("Background check timed out"));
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
    if (m_reason.isEmpty())
        interrupt(tr("Server checks cancelled."));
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
    if (foreground)
        emit ended();
    emit changed();
}
