#include "core/controllers/cloudAccount.h"
#include "core/controllers/cloudAccountBrand.h"
#include <QSignalSpy>

#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QUuid>
#include <QtTest>
#include <algorithm>
#include <cstring>

static cloudServerImport::Result unusedImporter(const QUrl &, const QString &, const QString &, const QJsonObject &,
                                                QString &)
{
    QTest::qFail("Unexpected server import", __FILE__, __LINE__);
    return cloudServerImport::Result::Invalid;
}

class BrowserCapture : public QObject
{
    Q_OBJECT
public:
    QUrl url;
    int opens = 0;
public slots:
    void open(const QUrl &target)
    {
        ++opens;
        url = target;
    }
};

class AccountReply : public QNetworkReply
{
public:
    AccountReply(const QNetworkRequest &request, const QJsonObject &response, QObject *parent)
        : QNetworkReply(parent), m_body(QJsonDocument(response).toJson(QJsonDocument::Compact))
    {
        setUrl(request.url());
        setRequest(request);
        setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, response.value("_status").toInt(200));
        open(ReadOnly);
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit readyRead();
            emit finished();
        });
    }

    void abort() override
    {
    }
    qint64 bytesAvailable() const override
    {
        return m_body.size() - m_read + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char *buffer, qint64 size) override
    {
        const auto length = std::min(size, qint64(m_body.size()) - m_read);
        if (length == 0)
            return -1;
        std::memcpy(buffer, m_body.constData() + m_read, size_t(length));
        m_read += length;
        return length;
    }

private:
    QByteArray m_body;
    qint64 m_read = 0;
};

class AccountNetwork : public QNetworkAccessManager
{
public:
    QList<QNetworkRequest> requests;
    QList<Operation> operations;
    QList<QByteArray> bodies;
    QList<QJsonObject> responses;

protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *data) override
    {
        requests.append(request);
        operations.append(op);
        bodies.append(data ? data->readAll() : QByteArray());
        return new AccountReply(request, responses.isEmpty() ? QJsonObject() : responses.takeFirst(), this);
    }
};

class TestCloudAccount : public QObject
{
    Q_OBJECT
private slots:
    void restoresIdentityAndRevokesTheRotatedSession()
    {
        AccountNetwork network;
        network.responses = { { { "access_token", "access" },
                                { "refresh_token", "rotated" },
                                { "token_type", "Bearer" },
                                { "expires_in", 3600 } },
                              { { "user", QJsonObject { { "name", "Test User" } } },
                                { "team", QJsonObject { { "name", "Test Team" } } } },
                              { { "signed_out", true } } };
        QVariantMap saved;
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; }, unusedImporter);
        account.restore({ { "service", cloudAccountBrand::id }, { "clientId", "client" }, { "refresh", "original" } });
        QTRY_VERIFY(account.signedIn());
        QCOMPARE(account.userName(), "Test User");
        QCOMPARE(account.teamName(), "Test Team");
        QCOMPARE(saved.value("refresh").toString(), "rotated");
        QCOMPARE(network.requests.size(), 2);
        QCOMPARE(network.requests[0].url(),
                 QUrl((QString::fromLatin1(cloudAccountBrand::origin) + "/vpn-desktop/oauth/token")));
        QCOMPARE(QUrlQuery(QString::fromUtf8(network.bodies[0])).queryItemValue("refresh_token"), "original");
        QCOMPARE(network.requests[1].rawHeader("Authorization"), "Bearer access");
        QCOMPARE(network.requests[1].url().path(), "/vpn-desktop/api/session");
        account.signOut();
        QTRY_VERIFY(!account.busy());
        QVERIFY(!account.hasSession());
        QVERIFY(account.userName().isEmpty());
        QVERIFY(account.teamName().isEmpty());
        QVERIFY(saved.isEmpty());
        QCOMPARE(network.operations.last(), QNetworkAccessManager::DeleteOperation);
        QCOMPARE(network.requests.last().rawHeader("Authorization"), "Bearer access");
    }

    void importOnlySignIn_data()
    {
        QTest::addColumn<bool>("play");
        QTest::newRow("legacy read-only service") << false;
        QTest::newRow("Play with creation offered") << true;
    }

    void importOnlySignIn()
    {
        QFETCH(bool, play);
        AccountNetwork network;
        network.responses = {
            { { "client_id", "client" },
              { "scope", "vpn:profile" },
              { "connections_scope", "vpn:connections:read" },
              { "redirect_uri", "http://127.0.0.1:43828/vpn/callback" },
              { "authorization_endpoint", (QString::fromLatin1(cloudAccountBrand::origin) + "/oauth/authorize") },
              { "token_endpoint", (QString::fromLatin1(cloudAccountBrand::origin) + "/vpn-desktop/oauth/token") } },
            { { "access_token", "authorized" }, { "refresh_token", "new-refresh" }, { "token_type", "Bearer" } },
            { { "user", QJsonObject { { "name", "User" } } }, { "team", QJsonObject { { "name", "Team" } } } },
            { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } }
        };
        BrowserCapture browser;
        QDesktopServices::setUrlHandler("https", &browser, "open");
        const auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        QVariantMap saved;
        if (play)
            network.responses.first().insert("create_scope", "vpn:servers:create");
        CloudAccount account(
                &network, [&](const QVariantMap &s) { saved = s; }, unusedImporter,
                play ? CloudAccount::Access::ImportOnly : CloudAccount::Access::CreateServers);
        QCOMPARE(account.serverCreationEnabled(), !play);
        QCOMPARE(account.profileUrl(), QUrl(QString::fromLatin1(cloudAccountBrand::origin) + "/settings/profile"));
        account.signIn();
        QTRY_VERIFY(!browser.url.isEmpty());
        const QUrlQuery query(browser.url);
        QCOMPARE(browser.url.path(), "/oauth/authorize");
        QCOMPARE(query.queryItemValue("scope", QUrl::FullyDecoded), "vpn:connections:read");
        QCOMPARE(query.queryItemValue("code_challenge_method"), "S256");
        QVERIFY(!query.queryItemValue("state").isEmpty());
        QTcpSocket callback;
        callback.connectToHost(QHostAddress::LocalHost, 43828);
        QTRY_COMPARE(callback.state(), QAbstractSocket::ConnectedState);
        callback.write("GET /vpn/callback?code=approved&state=" + query.queryItemValue("state").toLatin1()
                       + " HTTP/1.1\r\nHost: 127.0.0.1:43828\r\nConnection: close\r\n\r\n");
        QTRY_COMPARE(network.requests.size(), 4);
        QTRY_VERIFY(account.signedIn() && !account.pulling());
        QCOMPARE(saved.value("scope").toString(), "vpn:connections:read");
        QCOMPARE(network.operations[1], QNetworkAccessManager::PostOperation);
        QCOMPARE(network.operations[2], QNetworkAccessManager::GetOperation);
        QCOMPARE(network.operations[3], QNetworkAccessManager::GetOperation);
        QCOMPARE(network.requests[3].url().path(), "/vpn-desktop/api/servers");
        QCOMPARE(network.requests[3].rawHeader("Authorization"), "Bearer authorized");
        QVERIFY(!account.launchAuthorized());
        account.loadLaunchOffers("prepaid_monthly");
        account.createServer(0);
        account.retryLaunch();
        QCOMPARE(network.requests.size(), 4);
    }

    void importOnlyRejectsStoredCreationSession()
    {
        AccountNetwork network;
        QVariantMap saved { { "service", cloudAccountBrand::id },
                            { "scope", "vpn:servers:create" },
                            { "clientId", "client" },
                            { "refresh", "previous" } };
        CloudAccount account(
                &network, [&](const auto &session) { saved = session; }, unusedImporter,
                CloudAccount::Access::ImportOnly);
        account.restore(saved);
        QVERIFY(saved.isEmpty());
        QVERIFY(!account.hasSession());
        QVERIFY(!account.launchAuthorized());
        QVERIFY(network.requests.isEmpty());
    }

    void firstSignInAuthorizesImportAndCreation()
    {
        const QString origin = QString::fromLatin1(cloudAccountBrand::origin);
        AccountNetwork network;
        network.responses = { { { "client_id", "client" },
                                { "scope", "vpn:profile" },
                                { "connections_scope", "vpn:connections:read" },
                                { "create_scope", "vpn:servers:create" },
                                { "redirect_uri", "http://127.0.0.1:43828/vpn/callback" },
                                { "authorization_endpoint", origin + "/oauth/authorize" },
                                { "token_endpoint", origin + "/vpn-desktop/oauth/token" } },
                              { { "access_token", "access" }, { "refresh_token", "refresh" }, { "token_type", "Bearer" } },
                              { { "user", QJsonObject { { "name", "User" } } },
                                { "team", QJsonObject { { "name", "Team" } } },
                                { "launch_account", QJsonObject { { "user_id", "1" }, { "team_id", "7" } } } },
                              { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } },
                              { { "options", QJsonArray() } } };
        BrowserCapture browser;
        QDesktopServices::setUrlHandler("https", &browser, "open");
        const auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        QVariantMap saved;
        CloudAccount account(&network, [&](const QVariantMap &s) { saved = s; }, unusedImporter);
        account.signIn();
        QTRY_COMPARE(browser.opens, 1);
        const QUrlQuery query(browser.url);
        QCOMPARE(browser.url.host(), QUrl(origin).host());
        QCOMPARE(query.queryItemValue("scope", QUrl::FullyDecoded), "vpn:servers:create");
        QCOMPARE(query.queryItemValue("code_challenge_method"), "S256");
        QTcpSocket callback;
        callback.connectToHost(QHostAddress::LocalHost, 43828);
        QTRY_COMPARE(callback.state(), QAbstractSocket::ConnectedState);
        callback.write("GET /vpn/callback?code=approved&state=" + query.queryItemValue("state").toLatin1()
                       + " HTTP/1.1\r\nHost: 127.0.0.1:43828\r\nConnection: close\r\n\r\n");
        QTRY_VERIFY(account.launchAuthorized() && !account.pulling());
        QCOMPARE(saved.value("scope").toString(), "vpn:servers:create");
        QCOMPARE(network.requests.size(), 4);
        QCOMPARE(network.requests[3].url().path(), "/vpn-desktop/api/servers");
        QCOMPARE(network.operations[3], QNetworkAccessManager::GetOperation);
        account.loadLaunchOffers("prepaid_monthly");
        QTRY_COMPARE(account.launchPhase(), "choose");
        QCOMPARE(network.requests.size(), 5);
        QCOMPARE(network.operations.last(), QNetworkAccessManager::GetOperation);
        QCOMPARE(network.requests.last().url().path(), "/vpn-desktop/api/server-options");
        QCOMPARE(network.operations.count(QNetworkAccessManager::PostOperation), 1);
        QCOMPARE(network.requests[1].url().path(), "/vpn-desktop/oauth/token");
        QCOMPARE(browser.opens, 1);
    }

    void importsPagesOnRestoreAndRefreshKeepsExistingEntries()
    {
        AccountNetwork network;
        const QJsonObject identity { { "user", QJsonObject { { "name", "Test User" } } },
                                     { "team", QJsonObject { { "name", "Test Team" } } } };
        const QJsonObject session { { "access_token", "access" },
                                    { "refresh_token", "rotated" },
                                    { "token_type", "Bearer" },
                                    { "expires_in", 3600 } };
        auto row = [](const char *id, const char *name, const QJsonValue &profile) {
            return QJsonObject { { "id", id }, { "name", name }, { "profile", profile } };
        };
        auto firstServer = row("7", "First", QJsonObject { { "key", "a" } });
        firstServer.insert("country", "ES");
        firstServer.insert("location", "Madrid1");
        firstServer.insert("vendor", "vultr");
        const QJsonObject first { { "servers", QJsonArray { firstServer } }, { "next_after", "9" } };
        const QJsonObject last { { "servers", QJsonArray { row("11", "Desktop setup", QJsonValue::Null) } },
                                 { "next_after", QJsonValue::Null } };
        network.responses = { session, identity, first, last };
        QMap<QString, QString> local;
        CloudAccount account(
                &network, [](const QVariantMap &) { },
                [&](const QUrl &origin, const QString &id, const QString &name, const QJsonObject &profile,
                    QString &localId) {
                    localId = "local-" + id;
                    if (origin != QUrl(QString::fromLatin1(cloudAccountBrand::origin)))
                        return cloudServerImport::Result::Invalid;
                    if (local.contains(id))
                        return cloudServerImport::Result::Existing;
                    if (profile.isEmpty())
                        return cloudServerImport::Result::NoKey;
                    if (!profile.contains("key"))
                        return cloudServerImport::Result::Invalid;
                    local.insert(id, name);
                    return cloudServerImport::Result::Added;
                });
        QSignalSpy locations(&account, &CloudAccount::locationsChanged);
        account.restore({ { "service", cloudAccountBrand::id },
                          { "clientId", "client" },
                          { "refresh", "original" },
                          { "scope", "vpn:connections:read" } });
        QTRY_COMPARE(network.requests.size(), 4);
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(account.serverDetails()["local-7"].toMap()["vendor"].toString(), "vultr");
        QCOMPARE(locations.count(), 1);
        const auto persisted = locations.first().first().toMap()["local-7"].toMap();
        QCOMPARE(persisted["country"].toString(), "ES");
        QVERIFY(!persisted.contains("vendor"));
        QCOMPARE(local.size(), 1);
        QVERIFY(account.pullMessage().contains("Added 1"));
        QVERIFY(account.hasSyncedServers());
        const QVariantList needsSetup { QVariantMap {
                { "name", "Desktop setup" },
                { "profileMissing", true },
                { "setupUrl",
                  QUrl(QString::fromLatin1(cloudAccountBrand::origin) + "/vps/11?section=application#application") } } };
        QCOMPARE(account.serversNeedingSetup(), needsSetup);
        QCOMPARE(network.requests[2].url().path(), "/vpn-desktop/api/servers");
        QCOMPARE(network.requests[3].url().query(), "after=9");
        QCOMPARE(network.requests[2].rawHeader("Authorization"), "Bearer access");
        QCOMPARE(account.launchUrl(), QUrl(QString::fromLatin1(cloudAccountBrand::origin) + "/applications/amnezia"));

        local["7"] = "My own name";
        auto regularRow = firstServer;
        regularRow.remove("vendor");
        network.responses = { { { "servers", QJsonArray { regularRow } }, { "next_after", "9" } }, last };
        account.refreshServers();
        QVERIFY(!account.hasSyncedServers());
        QCOMPARE(account.serversNeedingSetup(), needsSetup);
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(network.requests.size(), 6);
        QCOMPARE(local["7"], "My own name");
        QVERIFY(!account.serverDetails()["local-7"].toMap().contains("vendor"));
        QCOMPARE(account.serverDetails()["local-7"].toMap()["country"].toString(), "ES");
        QVERIFY(account.pullMessage().contains("Already saved 1"));
        QVERIFY(account.hasSyncedServers());

        network.responses = { { { "servers", QJsonArray() }, { "next_after", "1" } },
                              { { "servers", QJsonArray() }, { "next_after", "1" } } };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QVERIFY(account.pullMessage().contains("invalid server list"));
        QVERIFY(!account.hasSyncedServers());
        QCOMPARE(account.serversNeedingSetup(), needsSetup);

        network.responses = { last };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QVERIFY(!account.hasSyncedServers());
        QCOMPARE(account.serversNeedingSetup(), needsSetup);

        network.responses = { { { "servers", QJsonArray {
            row("7", "First", QJsonValue::Null),
            row("11", "Desktop setup", QJsonObject { { "key", "b" } }),
            row("12", "Incomplete profile", QJsonObject { { "other", true } })
        } }, { "next_after", QJsonValue::Null } } };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QVERIFY(account.hasSyncedServers());
        QCOMPARE(account.pullMessage(), "Added 1 · Already saved 1");
        QCOMPARE(local["7"], "My own name");
        QVERIFY(!account.serverDetails()["local-7"].toMap().contains("vendor"));
        QCOMPARE(account.serverDetails()["local-7"].toMap()["country"].toString(), "ES");
        QCOMPARE(local["11"], "Desktop setup");
        const QVariantList incomplete { QVariantMap {
                { "name", "Incomplete profile" },
                { "profileMissing", false },
                { "setupUrl",
                  QUrl((QString::fromLatin1(cloudAccountBrand::origin) + "/vps/12?section=application#application")) } } };
        QCOMPARE(account.serversNeedingSetup(), incomplete);

        network.responses = { { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } } };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(local["7"], "My own name");
        QVERIFY(!account.serverDetails()["local-7"].toMap().contains("vendor"));
        QCOMPARE(account.serverDetails()["local-7"].toMap()["country"].toString(), "ES");
        QVERIFY(account.pullMessage().contains("No Amnezia servers"));
        QVERIFY(!account.hasSyncedServers());
        QVERIFY(account.serversNeedingSetup().isEmpty());
        for (int i = 1; i < network.operations.size(); ++i)
            QCOMPARE(network.operations[i], QNetworkAccessManager::GetOperation);

        network.responses = { first, QJsonObject { { "signed_out", true } } };
        account.refreshServers();
        account.signOut();
        QVERIFY(!account.hasSyncedServers());
        QVERIFY(account.serversNeedingSetup().isEmpty());
        QTRY_VERIFY(!account.busy());
        QCOMPARE(network.operations.last(), QNetworkAccessManager::DeleteOperation);
        QCOMPARE(local.size(), 2);
        QVERIFY(account.pullMessage().isEmpty());
        QVERIFY(account.serversNeedingSetup().isEmpty());
        QVERIFY(!account.hasSyncedServers());
    }

    void legacyProfileSessionRequiresFreshSignInForImports()
    {
        AccountNetwork network;
        network.responses = { { { "access_token", "old" }, { "refresh_token", "rotated" }, { "token_type", "Bearer" } },
                              { { "user", QJsonObject { { "name", "User" } } },
                                { "team", QJsonObject { { "name", "Team" } } } } };
        QVariantMap saved;
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; }, unusedImporter);
        account.restore({ { "service", cloudAccountBrand::id }, { "clientId", "client" }, { "refresh", "previous" } });
        QTRY_VERIFY(account.signedIn());
        QCOMPARE(network.requests.size(), 2);
        account.refreshServers();
        QTRY_VERIFY(!account.busy());
        QVERIFY(account.signedIn());
        QCOMPARE(account.userName(), "User");
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(!account.pullMessage().isEmpty());
        QVERIFY(!account.launchAuthorized());
        QCOMPARE(saved.value("refresh").toString(), "rotated");
        QCOMPARE(saved.value("scope").toString(), "vpn:profile");
    }

    void paidLaunchRetriesOnePersistedOrderAndImportsWhenReady()
    {
        const QJsonObject token { { "access_token", "access" },
                                  { "token_type", "Bearer" },
                                  { "refresh_token", "rotated" } };
        const QJsonObject profile { { "user", QJsonObject { { "name", "User" } } },
                                    { "team", QJsonObject { { "name", "Team" } } },
                                    { "launch_account", QJsonObject { { "user_id", "1" }, { "team_id", "7" } } } };
        const QJsonObject empty { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } };
        const QJsonObject offer { { "region", "region-1" },
                                  { "label", "London 1" },
                                  { "quote", QString(64, 'b') },
                                  { "currency", "USD" },
                                  { "amount_required_minor", 500 },
                                  { "affordable", true },
                                  { "ongoing", QJsonObject { { "period", "calendar_month" } } } };
        const QJsonObject ready { { "phase", "ready" },
                                  { "server",
                                    QJsonObject { { "id", "19" },
                                                  { "name", "example" },
                                                  { "profile", QJsonObject { { "defaultContainer", "amnezia-awg" } } } } } };
        QVariantMap saved { { "service", cloudAccountBrand::id },
                            { "clientId", "client" },
                            { "refresh", "refresh" },
                            { "scope", "vpn:servers:create" } };
        QByteArray original;
        const auto save = [&](const QVariantMap &value) { saved = value; };
        {
            AccountNetwork network;
            network.responses = { token, profile, empty, { { "options", QJsonArray { offer } } }, { { "_status", 503 } } };
            CloudAccount account(&network, save, unusedImporter);
            account.restore(saved);
            QTRY_VERIFY(account.launchAuthorized() && !account.pulling());
            account.loadLaunchOffers("prepaid_monthly");
            QTRY_COMPARE(account.launchPhase(), "choose");
            QCOMPARE(network.operations.count(QNetworkAccessManager::PostOperation), 1);
            account.createServer(0);
            account.createServer(0);
            QTRY_COMPARE(account.launchPhase(), "uncertain");
            original = network.bodies.last();
            const auto payload = QJsonDocument::fromJson(original).object();
            QVERIFY(!QUuid(payload.value("idempotency_key").toString()).isNull());
            QCOMPARE(payload.value("quote").toString(), QString(64, 'b'));
            QCOMPARE(saved.value("launchIntent").toMap().value("payload").toMap(), payload.toVariantMap());
            QCOMPARE(network.operations.count(QNetworkAccessManager::PostOperation), 2);
        }
        {
            AccountNetwork network;
            network.responses = { token,
                                  profile,
                                  empty,
                                  { { "id", "19" } },
                                  { { "phase", "installing" }, { "server", QJsonObject { { "id", "19" } } } } };
            CloudAccount account(&network, save, unusedImporter);
            account.restore(saved);
            QTRY_VERIFY(account.launchAuthorized() && !account.pulling());
            QCOMPARE(account.launchPhase(), "uncertain");
            QCOMPARE(network.operations.count(QNetworkAccessManager::PostOperation), 1);
            account.retryLaunch();
            QTRY_VERIFY(account.launchMessage().contains("Installing"));
            QCOMPARE(network.bodies.at(3), original);
            QCOMPARE(saved.value("launchIntent").toMap().value("id").toString(), "19");
        }
        {
            AccountNetwork network;
            network.responses = { token, profile, ready, empty };
            QString imported;
            CloudAccount account(
                    &network, save,
                    [&](const QUrl &, const QString &id, const QString &, const QJsonObject &, QString &localId) {
                        localId = "local-" + id;
                        imported = id;
                        return cloudServerImport::Result::Added;
                    });
            account.restore(saved);
            QTRY_COMPARE(account.launchPhase(), "ready");
            QCOMPARE(imported, "19");
            QCOMPARE(network.requests.at(2).url().path(), "/vpn-desktop/api/servers/19");
            QCOMPARE(network.operations.count(QNetworkAccessManager::PostOperation), 1);
            QVERIFY(!saved.contains("launchIntent"));
            QCOMPARE(account.orderUrl().path(), "/vps/19");
        }
    }

    void readConsentAndAnotherTeamCannotReplayAPurchase()
    {
        AccountNetwork network;
        QVariantMap saved { { "service", cloudAccountBrand::id },
                            { "clientId", "client" },
                            { "refresh", "refresh" },
                            { "scope", "vpn:connections:read" } };
        const QJsonObject token { { "access_token", "access" },
                                  { "token_type", "Bearer" },
                                  { "refresh_token", "rotated" } };
        const QJsonObject identity { { "user", QJsonObject { { "name", "User" } } },
                                     { "team", QJsonObject { { "name", "Team" } } } };
        const QJsonObject empty { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } };
        network.responses = { token, identity, empty };
        CloudAccount account(&network, [&](const QVariantMap &value) { saved = value; }, unusedImporter);
        account.restore(saved);
        QTRY_VERIFY(account.signedIn() && !account.pulling());
        account.createServer(0);
        account.loadLaunchOffers("prepaid_monthly");
        QCOMPARE(network.requests.size(), 3);
        QTRY_VERIFY(account.signedIn());
        QVERIFY(!account.launchAuthorized());
        QCOMPARE(saved.value("scope").toString(), "vpn:connections:read");
        saved["scope"] = "vpn:servers:create";
        saved["launchIntent"] =
                QVariantMap { { "owner", QVariantMap { { "user_id", "1" }, { "team_id", "5" } } }, { "id", "19" } };
        auto other = identity;
        other.insert("launch_account", QJsonObject { { "user_id", "1" }, { "team_id", "7" } });
        network.responses = { token, other, empty };
        CloudAccount next(&network, [&](const QVariantMap &value) { saved = value; }, unusedImporter);
        next.restore(saved);
        QTRY_VERIFY(next.launchAuthorized() && !next.pulling());
        QVERIFY(!saved.contains("launchIntent"));
        QCOMPARE(next.launchPhase(), "idle");
        QCOMPARE(network.requests.size(), 6);
    }

    void canceledDiscoveryCannotChangeTheNextSignIn()
    {
        AccountNetwork network;
        CloudAccount account(&network, [](const QVariantMap &) { }, unusedImporter);
        account.signIn();
        QVERIFY(account.canCancel());
        account.cancel();
        account.signIn();
        QTRY_VERIFY(!account.busy());
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(!account.signedIn());
        QVERIFY(!account.hasSession());
        QVERIFY(!account.message().isEmpty());
    }

    void rejectsUnrecognizedStoredServiceWithoutSendingCredentials()
    {
        AccountNetwork network;
        QVariantMap saved { { "refresh", "saved" } };
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; }, unusedImporter);
        const auto foreignService =
                QString::fromLatin1(cloudAccountBrand::id) == "atmoscompute" ? "cloudcompute" : "atmoscompute";
        account.restore({ { "service", foreignService }, { "clientId", "client" }, { "refresh", "saved" } });
        QVERIFY(network.requests.isEmpty());
        QVERIFY(saved.isEmpty());
        QVERIFY(!account.busy());
    }
};

QTEST_GUILESS_MAIN(TestCloudAccount)
#include "testCloudAccount.moc"
