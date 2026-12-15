#include "core/controllers/cloudAccount.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QtTest>
#include <algorithm>
#include <cstring>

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
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; });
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

    void canceledDiscoveryCannotChangeTheNextSignIn()
    {
        AccountNetwork network;
        CloudAccount account(&network, [](const QVariantMap &) { });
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
        CloudAccount account(&network, [&](const QVariantMap &session) { saved = session; });
        account.restore({ { "service", "unknown" }, { "clientId", "client" }, { "refresh", "saved" } });
        account.signIn("unknown");
        QVERIFY(network.requests.isEmpty());
        QVERIFY(saved.isEmpty());
        QVERIFY(!account.busy());
    }
};

QTEST_GUILESS_MAIN(TestCloudAccount)
#include "testCloudAccount.moc"
