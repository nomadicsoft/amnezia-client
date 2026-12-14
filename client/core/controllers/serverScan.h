#pragma once

#include <QCache>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

class ServerScan : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QVariantMap results READ results NOTIFY changed)

public:
    explicit ServerScan(QObject *parent = nullptr);
    enum class Outcome {
        Working,
        DnsFailed,
        HttpsFailed,
        Inconclusive
    };
    Q_ENUM(Outcome)
    bool running() const
    {
        return m_phase != Phase::Idle;
    }
    QString status() const
    {
        return m_status;
    }
    QVariantMap results() const
    {
        return m_results;
    }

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
    void backgroundResult(quint64 token, const QString &result);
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
    void viewingResults(bool visible);
    void checkBackgroundProfile(const QString &id, quint64 token);
    void openProfile(const QString &id, quint64 token);
    void stopTunnel(quint64 token);
    void checkTunnel(quint64 token, const QString &address);
    void cancelCheck();
    void ended();

protected:
    bool isCurrent(quint64 token) const
    {
        return running() && m_token == token;
    }

private slots:
    void timedOut();

private:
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
};
