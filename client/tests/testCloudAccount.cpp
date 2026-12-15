#include "core/controllers/cloudAccount.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QtTest>
#include <algorithm>
#include <cstring>

static cloudServerImport::Result unusedImporter(const QUrl &, const QString &, const QString &, const QJsonObject &)
{
    QTest::qFail("Unexpected server import", __FILE__, __LINE__);
    return cloudServerImport::Result::Invalid;
}

class BrowserCapture : public QObject
{
    Q_OBJECT
public:
    QUrl url;
public slots:
    void open(const QUrl &target)
    {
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
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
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
        account.restore({ { "service", "atmoscompute" }, { "clientId", "client" }, { "refresh", "original" } });
        QTRY_VERIFY(account.signedIn());
        QCOMPARE(account.userName(), "Test User");
        QCOMPARE(account.teamName(), "Test Team");
        QCOMPARE(saved.value("refresh").toString(), "rotated");
        QCOMPARE(network.requests.size(), 2);
        QCOMPARE(network.requests[0].url(), QUrl("https://app.atmoscompute.com/vpn-desktop/oauth/token"));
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

    void newBrowserConsentPullsImmediatelyAfterCodeExchange()
    {
        AccountNetwork network;
        network.responses = {
            { { "client_id", "client" },
              { "scope", "vpn:profile" },
              { "connections_scope", "vpn:connections:read" },
              { "redirect_uri", "http://127.0.0.1:43828/vpn/callback" },
              { "authorization_endpoint", "https://app.atmoscompute.com/oauth/authorize" },
              { "token_endpoint", "https://app.atmoscompute.com/vpn-desktop/oauth/token" } },
            { { "access_token", "authorized" }, { "refresh_token", "new-refresh" }, { "token_type", "Bearer" } },
            { { "user", QJsonObject { { "name", "User" } } }, { "team", QJsonObject { { "name", "Team" } } } },
            { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } }
        };
        BrowserCapture browser;
        QDesktopServices::setUrlHandler("https", &browser, "open");
        const auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        QVariantMap saved;
        CloudAccount account(&network, [&](const QVariantMap &s) { saved = s; }, unusedImporter);
        account.signIn("atmoscompute");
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
        const QJsonObject first { { "servers", QJsonArray { row("7", "First", QJsonObject { { "key", "a" } }) } },
                                  { "next_after", "9" } };
        const QJsonObject last { { "servers", QJsonArray { row("11", "Desktop setup", QJsonValue::Null) } },
                                 { "next_after", QJsonValue::Null } };
        network.responses = { session, identity, first, last };
        QMap<QString, QString> local;
        CloudAccount account(
                &network, [](const QVariantMap &) { },
                [&](const QUrl &origin, const QString &id, const QString &name, const QJsonObject &profile) {
                    if (origin != QUrl("https://app.atmoscompute.com"))
                        return cloudServerImport::Result::Invalid;
                    if (local.contains(id))
                        return cloudServerImport::Result::Existing;
                    if (profile.isEmpty())
                        return cloudServerImport::Result::NoKey;
                    local.insert(id, name);
                    return cloudServerImport::Result::Added;
                });
        account.restore({ { "service", "atmoscompute" },
                          { "clientId", "client" },
                          { "refresh", "original" },
                          { "scope", "vpn:connections:read" } });
        QTRY_COMPARE(network.requests.size(), 4);
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(local.size(), 1);
        QVERIFY(account.pullMessage().contains("Added 1"));
        QVERIFY(account.pullMessage().contains("Desktop setup"));
        QCOMPARE(network.requests[2].url().path(), "/vpn-desktop/api/servers");
        QCOMPARE(network.requests[3].url().query(), "after=9");
        QCOMPARE(network.requests[2].rawHeader("Authorization"), "Bearer access");
        QCOMPARE(account.launchUrl(), QUrl("https://app.atmoscompute.com/applications/amnezia"));

        local["7"] = "My own name";
        network.responses = { first, last };
        account.refreshServers();
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(network.requests.size(), 6);
        QCOMPARE(local["7"], "My own name");
        QVERIFY(account.pullMessage().contains("Already saved 1"));

        network.responses = { { { "servers", QJsonArray() }, { "next_after", "1" } },
                              { { "servers", QJsonArray() }, { "next_after", "1" } } };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QVERIFY(account.pullMessage().contains("invalid server list"));
        network.responses = { { { "servers", QJsonArray() }, { "next_after", QJsonValue::Null } } };
        account.refreshServers();
        QTRY_VERIFY(!account.pulling());
        QCOMPARE(local["7"], "My own name");
        QVERIFY(account.pullMessage().contains("No Amnezia servers"));
        for (int i = 1; i < network.operations.size(); ++i)
            QCOMPARE(network.operations[i], QNetworkAccessManager::GetOperation);

        network.responses = { first, QJsonObject { { "signed_out", true } } };
        account.refreshServers();
        account.signOut();
        QTRY_VERIFY(!account.busy());
        QCOMPARE(network.operations.last(), QNetworkAccessManager::DeleteOperation);
        QCOMPARE(local.size(), 1);
        QVERIFY(account.pullMessage().isEmpty());
    }

    void legacyRefreshDiscoversConsentAndKeepsThePreviousSessionWhenUnavailable()
    {
        AccountNetwork network;
        network.responses = { { { "access_token", "old" }, { "refresh_token", "rotated" }, { "token_type", "Bearer" } },
                              { { "user", QJsonObject { { "name", "User" } } },
                                { "team", QJsonObject { { "name", "Team" } } } },
                              { { "client_id", "client" },
                                { "scope", "vpn:profile" },
                                { "redirect_uri", "http://127.0.0.1:43828/vpn/callback" },
                                { "authorization_endpoint", "https://app.cloudcompute.ru/oauth/authorize" },
                                { "token_endpoint", "https://app.cloudcompute.ru/vpn-desktop/oauth/token" } } };
        QVariantMap saved;
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; }, unusedImporter);
        account.restore({ { "service", "cloudcompute" }, { "clientId", "client" }, { "refresh", "previous" } });
        QTRY_VERIFY(account.signedIn());
        QCOMPARE(network.requests.size(), 2);
        account.refreshServers();
        QTRY_VERIFY(!account.busy());
        QVERIFY(account.signedIn());
        QCOMPARE(account.userName(), "User");
        QCOMPARE(network.requests.size(), 3);
        QCOMPARE(network.requests.last().url().path(), "/vpn-desktop/auth/config");
        QVERIFY(!network.requests.last().hasRawHeader("Authorization"));
        QCOMPARE(saved.value("refresh").toString(), "rotated");
        QCOMPARE(saved.value("scope").toString(), "vpn:profile");
    }

    void canceledDiscoveryCannotChangeTheNextSignIn()
    {
        AccountNetwork network;
        CloudAccount account(&network, [](const QVariantMap &) { }, unusedImporter);
        account.signIn("cloudcompute");
        QVERIFY(account.canCancel());
        account.cancel();
        account.signIn("atmoscompute");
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
        account.restore({ { "service", "unknown" }, { "clientId", "client" }, { "refresh", "saved" } });
        account.signIn("unknown");
        QVERIFY(network.requests.isEmpty());
        QVERIFY(saved.isEmpty());
        QVERIFY(!account.busy());
    }
};

QTEST_GUILESS_MAIN(TestCloudAccount)
#include "testCloudAccount.moc"
