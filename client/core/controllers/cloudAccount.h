#ifndef CLOUDACCOUNT_H
#define CLOUDACCOUNT_H

#include "cloudServerImport.h"

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <functional>

class QNetworkAccessManager;
class QOAuth2AuthorizationCodeFlow;
class QOAuthHttpServerReplyHandler;

class CloudAccount : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY changed)
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY changed)
    Q_PROPERTY(bool hasSession READ hasSession NOTIFY changed)
    Q_PROPERTY(QString userName READ userName NOTIFY changed)
    Q_PROPERTY(QString teamName READ teamName NOTIFY changed)
    Q_PROPERTY(bool pulling READ pulling NOTIFY changed)
    Q_PROPERTY(QString pullMessage READ pullMessage NOTIFY changed)
    Q_PROPERTY(QUrl launchUrl READ launchUrl NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    using SessionWriter = std::function<void(const QVariantMap &)>;
    using ServerImporter =
            std::function<cloudServerImport::Result(const QUrl &, const QString &, const QString &, const QJsonObject &)>;
    CloudAccount(QNetworkAccessManager *network, SessionWriter save, ServerImporter importer, QObject *parent = nullptr);
    void restore(const QVariantMap &session);

    bool busy() const
    {
        return m_state == SigningIn || m_state == Loading || m_state == SigningOut;
    }
    bool canCancel() const
    {
        return m_state == SigningIn;
    }
    bool signedIn() const
    {
        return m_state == SignedIn;
    }
    bool hasSession() const
    {
        return !m_session.isEmpty();
    }
    QString userName() const
    {
        return m_user;
    }
    QString teamName() const
    {
        return m_team;
    }
    QString message() const
    {
        return m_message;
    }

    bool pulling() const
    {
        return m_pulling;
    }
    QString pullMessage() const
    {
        return m_pullMessage;
    }
    QUrl launchUrl() const
    {
        return m_origin.resolved(QUrl("/applications/amnezia"));
    }

    Q_INVOKABLE void refreshServers();
    Q_INVOKABLE void signIn(const QString &service);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void retry();
    Q_INVOKABLE void signOut();

signals:
    void changed();

private:
    enum State {
        SignedOut,
        SigningIn,
        Loading,
        SignedIn,
        Retry,
        SigningOut
    };
    void createFlow(const QString &service);
    void discover(const QString &service, bool upgrade);
    void requestServers(quint64 after);
    void finishPull(const QString &error = { });
    void beginBrowser(const QString &clientId);
    void requestProfile();
    void revoke();
    void resetFlow();
    void resumePreviousSession(const QString &message = { });
    void setState(State state, const QString &message = {});
    void forget(const QString &message = {});
    void failed(const QString &message);

    QNetworkAccessManager *m_network;
    SessionWriter m_save;
    ServerImporter m_importer;
    QByteArray m_scope;
    QString m_pullMessage;
    QStringList m_missingKeys;
    int m_added = 0;
    int m_existing = 0;
    QStringList m_invalidProfiles;
    quint64 m_pullRun = 0;
    bool m_pulling = false;
    bool m_autoPull = true;
    QOAuth2AuthorizationCodeFlow *m_previousFlow = nullptr;
    QOAuth2AuthorizationCodeFlow *m_flow = nullptr;
    QOAuthHttpServerReplyHandler *m_listener = nullptr;
    QTimer m_deadline;
    QVariantMap m_session;
    QString m_service;
    QUrl m_origin;
    QString m_user;
    QString m_team;
    QString m_message;
    State m_state = SignedOut;
};
#endif
