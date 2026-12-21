#ifndef CLOUDACCOUNT_H
#define CLOUDACCOUNT_H

#include "cloudServerImport.h"

#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class QNetworkAccessManager;
class QNetworkRequest;
class QOAuth2AuthorizationCodeFlow;
class QOAuthHttpServerReplyHandler;

class CloudAccount : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString serviceName READ serviceName CONSTANT)
    Q_PROPERTY(QUrl websiteUrl READ websiteUrl CONSTANT)
    Q_PROPERTY(QUrl profileUrl READ profileUrl CONSTANT)
    Q_PROPERTY(QVariantMap serverDetails READ serverDetails NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY changed)
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY changed)
    Q_PROPERTY(bool hasSession READ hasSession NOTIFY changed)
    Q_PROPERTY(QString userName READ userName NOTIFY changed)
    Q_PROPERTY(QString teamName READ teamName NOTIFY changed)
    Q_PROPERTY(bool pulling READ pulling NOTIFY changed)
    Q_PROPERTY(QString pullMessage READ pullMessage NOTIFY changed)
    Q_PROPERTY(bool hasSyncedServers READ hasSyncedServers NOTIFY changed)
    Q_PROPERTY(QVariantList serversNeedingSetup READ serversNeedingSetup NOTIFY changed)
    Q_PROPERTY(bool serverCreationEnabled READ serverCreationEnabled CONSTANT)
    Q_PROPERTY(bool launchAuthorized READ launchAuthorized NOTIFY changed)
    Q_PROPERTY(QString launchPhase READ launchPhase NOTIFY launchChanged)
    Q_PROPERTY(QString launchMessage READ launchMessage NOTIFY launchChanged)
    Q_PROPERTY(QString billingMode READ billingMode NOTIFY launchChanged)
    Q_PROPERTY(QVariantList launchOffers READ launchOffers NOTIFY launchChanged)
    Q_PROPERTY(QUrl orderUrl READ orderUrl NOTIFY launchChanged)
    Q_PROPERTY(QUrl launchUrl READ launchUrl NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    enum class Access {
        ImportOnly,
        CreateServers
    };

    using SessionWriter = std::function<void(const QVariantMap &)>;
    using ServerImporter = std::function<cloudServerImport::Result(const QUrl &, const QString &, const QString &,
                                                                   const QJsonObject &, QString &)>;
    CloudAccount(QNetworkAccessManager *network, SessionWriter save, ServerImporter importer,
                 Access access = Access::CreateServers, QObject *parent = nullptr);
    void restore(const QVariantMap &session);

    void restoreLocations(const QVariantMap &locations);
    QString serviceName() const;
    QUrl websiteUrl() const;
    QUrl profileUrl() const
    {
        return m_origin.resolved(QUrl("/settings/profile"));
    }
    QVariantMap serverDetails() const
    {
        return m_serverDetails;
    }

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
    bool hasSyncedServers() const
    {
        return m_hasSyncedServers;
    }
    QVariantList serversNeedingSetup() const
    {
        return m_serversNeedingSetup;
    }
    QUrl launchUrl() const
    {
        return m_origin.resolved(QUrl("/applications/amnezia"));
    }

    bool serverCreationEnabled() const
    {
        return m_access == Access::CreateServers;
    }

    bool launchAuthorized() const;
    QUrl orderUrl() const;
    QString launchPhase() const
    {
        return m_launchPhase;
    }
    QString launchMessage() const
    {
        return m_launchMessage;
    }
    QString billingMode() const
    {
        return m_billingMode;
    }
    QVariantList launchOffers() const
    {
        return m_launchOffers;
    }

    Q_INVOKABLE void loadLaunchOffers(const QString &mode);
    Q_INVOKABLE void createServer(int offerIndex);
    Q_INVOKABLE void retryLaunch();
    Q_INVOKABLE void finishLaunch();
    Q_INVOKABLE void refreshServers();
    Q_INVOKABLE void signIn();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void retry();
    Q_INVOKABLE void signOut();

signals:
    void changed();
    void launchChanged();
    void locationsChanged(const QVariantMap &locations);

private:
    enum State {
        SignedOut,
        SigningIn,
        Loading,
        SignedIn,
        Retry,
        SigningOut
    };
    void createFlow();
    cloudServerImport::Result importServer(const QJsonObject &server);
    void suspendLaunch();
    void resumeLaunch(const QJsonObject &identity);
    void setLaunchState(const QString &phase, const QString &message = { });
    void storeLaunchIntent(const QVariantMap &intent);
    QNetworkRequest launchRequest(const QString &path) const;
    void submitLaunch();
    void pollLaunch();
    void processLaunchStatus(const QJsonObject &status);
    static bool validOffer(const QJsonObject &offer, bool hourly);
    void requestServers(quint64 after);
    void saveLocations();
    void finishPull(const QString &error = { });
    void resetPull();
    void beginBrowser(const QString &clientId);
    void requestProfile();
    void revoke();
    void resetFlow();
    void setState(State state, const QString &message = {});
    void forget(const QString &message = {});
    void failed(const QString &message);

    QNetworkAccessManager *m_network;
    SessionWriter m_save;
    ServerImporter m_importer;
    const Access m_access;
    QByteArray m_scope;
    QString m_pullMessage;
    QVariantList m_serversNeedingSetup;
    QVariantList m_pendingSetup;
    int m_added = 0;
    int m_existing = 0;
    quint64 m_pullRun = 0;
    bool m_pulling = false;
    bool m_hasSyncedServers = false;
    bool m_autoPull = true;
    QOAuth2AuthorizationCodeFlow *m_flow = nullptr;
    QOAuthHttpServerReplyHandler *m_listener = nullptr;
    QTimer m_deadline;
    QTimer m_launchPoll;
    QVariantMap m_launchIdentity;
    QVariantList m_launchOffers;
    QString m_billingMode = QStringLiteral("prepaid_monthly");
    QString m_launchPhase = QStringLiteral("idle");
    QString m_launchMessage;
    QString m_orderId;
    quint64 m_launchRun = 0;
    QVariantMap m_session;
    QVariantMap m_serverDetails;
    QVariantMap m_locations;
    bool m_locationsDirty = false;
    const QUrl m_origin;
    QString m_user;
    QString m_team;
    QString m_message;
    State m_state = SignedOut;
};
#endif
