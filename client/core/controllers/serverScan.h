#pragma once

#include <QCache>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <optional>

class ServerScan : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString connectedServerId READ connectedServerId NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool blocked READ blocked NOTIFY changed)
    Q_PROPERTY(qreal backgroundProgress READ backgroundProgress NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QVariantMap results READ results NOTIFY changed)
    Q_PROPERTY(QVariantMap health READ health NOTIFY healthChanged)
    Q_PROPERTY(bool automaticChecks READ automaticChecks WRITE setAutomaticChecks NOTIFY automaticChecksChanged)

public:
    explicit ServerScan(QObject *parent = nullptr);
    enum class Outcome {
        Working,
        DnsFailed,
        HttpsFailed,
        Inconclusive,
        AdapterUnavailable,
        AppSplit
    };
    Q_ENUM(Outcome)
    QString connectedServerId() const
    {
        return m_connectedId;
    }
    bool running() const
    {
        return m_phase != Phase::Idle;
    }
    bool blocked() const
    {
        return m_blocked;
    }
    qreal backgroundProgress() const
    {
        if (!background() || m_profiles.isEmpty())
            return -1;
        return qreal(m_index + (m_phase == Phase::BackgroundNext ? 1 : 0)) / m_profiles.size();
    }
    QString status() const
    {
        return m_status;
    }
    QVariantMap results() const
    {
        return m_results;
    }
    QVariantMap health() const { return m_health; }
    QVariantList healthHistory() const { return m_healthHistory; }
    bool automaticChecks() const { return m_automaticChecks; }
    void setAutomaticChecks(bool enabled);
    void scheduleAutomaticCheck();
    void restoreHealth(const QVariantList &history);
    void forgetProfile(const QString &id);
    void resetProfiles();

    bool background() const
    {
        return m_phase == Phase::Background || m_phase == Phase::BackgroundNext;
    }
    Q_INVOKABLE void start();
    Q_INVOKABLE void startBackground();
    Q_INVOKABLE void viewResults(bool visible)
    {
        emit viewingResults(visible);
    }
    void beginBackground(const QStringList &profiles);
    void backgroundResult(quint64 token, const QString &result, std::optional<bool> online = std::nullopt,
                          bool attempted = false);
    void observeNetwork(const QByteArray &network);
    Q_INVOKABLE void cancel();
    void begin(const QStringList &profiles, const QString &previousConnection);
    void unavailable(const QString &reason);
    void manualDisconnect();
    void networkChanged();
    void connected(quint64 token, const QString &address);
    void connectionFailed(quint64 token, const QString &reason = { });
    void checked(quint64 token, Outcome outcome);
    void stopped(quint64 token, bool success);

signals:
    void changed();
    void startRequested();
    void backgroundStartRequested();
    void automaticCheckRequested();
    void automaticChecksChanged();
    void healthChanged();
    void healthHistoryChanged();
    void viewingResults(bool visible);
    void checkBackgroundProfile(const QString &id, quint64 token);
    void openProfile(const QString &id, quint64 token);
    void stopTunnel(quint64 token);
    void checkTunnel(quint64 token, const QString &address);
    void cancelCheck();
    void ended();

protected:
    void setConnectedServerId(const QString &id)
    {
        if (m_connectedId != id) {
            m_connectedId = id;
            emit changed();
        }
    }
    bool isCurrent(quint64 token) const
    {
        return running() && m_token == token;
    }

private slots:
    void timedOut();
    void runAutomaticCheck();

private:
    QString m_connectedId;
    enum class Phase {
        Idle,
        Background,
        BackgroundNext,
        Stopping,
        Connecting,
        Checking,
        Restoring
    };
    bool prepare(const QStringList &profiles);
    void nextBackground();
    void stop();
    void finish();
    void interrupt(const QString &reason);
    void record(const QString &result);
    void open(const QString &profile, Phase phase);
    void recordHealth(const QString &id, std::optional<bool> online, bool attempted = false);
    void refreshHealth();
    int historyIndex() const;

    Phase m_phase = Phase::Idle;
    quint64 m_token = 0;
    QTimer m_deadline;
    QStringList m_profiles;
    int m_index = -1;
    QString m_restoreId;
    QString m_reason;
    QString m_status;
    QVariantMap m_results;
    QByteArray m_networkKey;
    QCache<QByteArray, QVariantMap> m_networkResults { 8 };
    QTimer m_automaticTimer;
    bool m_automaticChecks = false;
    bool m_automaticRun = false;
    bool m_blocked = false;
    bool m_checkAgain = false;
    QString m_networkId;
    QVariantList m_healthHistory;
    QVariantMap m_health;
};
