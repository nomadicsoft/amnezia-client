#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QQueue>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include "core/network/appUpdateClient.h"

#ifdef Q_OS_WIN
    #include "platforms/windows/updateInstaller.h"
#endif

namespace
{
    const QUrl feed("https://atmoscompute.com/vpn/windows/stable.json");
    const QByteArray installer("test installer bytes");

    QJsonObject manifest(const QString &version = "5.1.1.12")
    {
        return {
            { "schema", 1 },
            { "product", "AtmosVPN" },
            { "platform", "windows-x64" },
            { "channel", "stable" },
            { "version", version },
            { "commit", QString(40, 'a') },
            { "releaseDate", "2026-12-22" },
            { "description", "Release notes" },
            { "changes", QJsonArray { "Improved checks" } },
            { "installer",
              QJsonObject {
                      { "url",
                        feed.resolved(QUrl(QString("releases/%1/AtmosVPN_%1_windows_x64.exe").arg(version))).toString() },
                      { "size", installer.size() },
                      { "sha256",
                        QString::fromLatin1(QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex()) } } }
        };
    }

    struct Response
    {
        QByteArray data;
        int status = 200;
        int delay = 0;
    };

    class Reply : public QNetworkReply
    {
    public:
        Reply(const QNetworkRequest &request, const Response &response, QObject *parent)
            : QNetworkReply(parent), m_data(response.data)
        {
            setRequest(request);
            setUrl(request.url());
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, response.status);
            if (response.status >= 400)
                setError(ContentNotFoundError, "HTTP error");
            open(QIODevice::ReadOnly);
            QTimer::singleShot(response.delay, this, [this] {
                emit readyRead();
                if (!isFinished()) {
                    setFinished(true);
                    emit finished();
                }
            });
        }

        void abort() override
        {
            if (isFinished())
                return;
            setError(OperationCanceledError, "Cancelled");
            setFinished(true);
            emit finished();
        }

        qint64 bytesAvailable() const override
        {
            return m_data.size() - m_offset + QNetworkReply::bytesAvailable();
        }

        qint64 readData(char *data, qint64 maxSize) override
        {
            const auto count = qMin(maxSize, qint64(m_data.size() - m_offset));
            if (!count)
                return -1;
            memcpy(data, m_data.constData() + m_offset, size_t(count));
            m_offset += count;
            return count;
        }

    private:
        QByteArray m_data;
        qint64 m_offset = 0;
    };

    class Network : public QNetworkAccessManager
    {
    public:
        QQueue<Response> responses;
        QList<QNetworkRequest> requests;
        QPointer<QNetworkReply> lastReply;

        QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
        {
            requests.append(request);
            lastReply = new Reply(request, responses.isEmpty() ? Response { {}, 404 } : responses.dequeue(), this);
            return lastReply;
        }
    };
}

class AppUpdatesTest : public QObject
{
    Q_OBJECT
private slots:
    void versionComparison()
    {
        const auto release = AppRelease::parse(QJsonDocument(manifest()).toJson(), feed);
        QVERIFY(release);
        QVERIFY(release->newerThan("5.1.1.9"));
        QVERIFY(!release->newerThan("5.1.1.12"));
        QVERIFY(!release->newerThan("5.1.1.13"));
        QVERIFY(!release->newerThan("5.2.0.0"));
        QVERIFY(!release->newerThan("invalid"));
        QCOMPARE(release->changes, QStringList { "Improved checks" });
    }

    void invalidManifests_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QJsonValue>("value");
        QTest::newRow("schema") << QString("schema") << QJsonValue(2);
        QTest::newRow("product") << QString("product") << QJsonValue("AmneziaVPN");
        QTest::newRow("platform") << QString("platform") << QJsonValue("windows-arm64");
        QTest::newRow("channel") << QString("channel") << QJsonValue("beta");
        QTest::newRow("suffix") << QString("version") << QJsonValue("5.1.1.12-beta");
        QTest::newRow("leading-zero") << QString("version") << QJsonValue("5.01.1.12");
        QTest::newRow("overflow") << QString("version") << QJsonValue("5.1.1.65536");
        QTest::newRow("commit") << QString("commit") << QJsonValue("short");
        QTest::newRow("date") << QString("releaseDate") << QJsonValue("invalid");
        QTest::newRow("hash") << QString("sha256") << QJsonValue("missing");
        QTest::newRow("size") << QString("size") << QJsonValue(0);
        QTest::newRow("fractional-size") << QString("size") << QJsonValue(19.5);
        QTest::newRow("oversized") << QString("size") << QJsonValue(2147483649.0);
        QTest::newRow("http") << QString("url") << QJsonValue("http://atmoscompute.com/vpn/windows/installer.exe");
        QTest::newRow("foreign-origin") << QString("url") << QJsonValue("https://example.com/installer.exe");
        QTest::newRow("wrong-version")
                << QString("url")
                << QJsonValue(
                           "https://atmoscompute.com/vpn/windows/releases/5.1.1.13/AtmosVPN_5.1.1.13_windows_x64.exe");
        QTest::newRow("query") << QString("url")
                               << QJsonValue(manifest()["installer"].toObject()["url"].toString() + "?file=other");
    }

    void invalidManifests()
    {
        QFETCH(QString, field);
        QFETCH(QJsonValue, value);
        auto data = manifest();
        if (QStringList { "url", "sha256", "size" }.contains(field)) {
            auto artifact = data["installer"].toObject();
            artifact[field] = value;
            data["installer"] = artifact;
        } else {
            data[field] = value;
        }
        QVERIFY(!AppRelease::parse(QJsonDocument(data).toJson(), feed));
    }

    void malformedFeed()
    {
        QVERIFY(!AppRelease::parse("not json", feed));
        QVERIFY(!AppRelease::parse("[]", feed));
        QVERIFY(!AppRelease::parse(QByteArray(65537, ' '), feed));
        QVERIFY(!AppRelease::parse(QJsonDocument(manifest()).toJson(), QUrl("http://atmoscompute.com/stable.json")));
    }

    void checkAndDownload()
    {
        Network network;
        network.responses.enqueue({ QJsonDocument(manifest()).toJson() });
        network.responses.enqueue({ installer });
        AppUpdateClient client(&network, feed, "5.1.1.11");
        QSignalSpy found(&client, &AppUpdateClient::available);
        QSignalSpy ready(&client, &AppUpdateClient::downloaded);
        QSignalSpy busy(&client, &AppUpdateClient::checkingChanged);
        client.check();
        client.check();
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(client.checking());
        QTRY_COMPARE(found.size(), 1);
        QVERIFY(!client.checking());
        QCOMPARE(busy.size(), 2);
        QCOMPARE(network.requests.first().url(), feed);
        QCOMPARE(network.requests.first().attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::SameOriginRedirectPolicy));
        client.download();
        client.download();
        client.check();
        QCOMPARE(network.requests.size(), 2);
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(client.release()->matchesFile(client.installerPath()));
        QFile changed(client.installerPath());
        QVERIFY(changed.open(QIODevice::WriteOnly));
        changed.write("tampered");
        changed.close();
        QVERIFY(!client.release()->matchesFile(client.installerPath()));
    }

    void failedChecks_data()
    {
        QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<int>("status");
        QTest::newRow("missing") << QByteArray("not found") << 404;
        QTest::newRow("malformed") << QByteArray("oops") << 200;
        QTest::newRow("oversized") << QByteArray(65537, 'x') << 200;
        QTest::newRow("wrong-success-code") << QJsonDocument(manifest()).toJson() << 206;
    }

    void failedChecks()
    {
        QFETCH(QByteArray, payload);
        QFETCH(int, status);
        Network network;
        network.responses.enqueue({ payload, status });
        AppUpdateClient client(&network, feed, "5.1.1.11");
        QSignalSpy failed(&client, &AppUpdateClient::checkFailed);
        QSignalSpy current(&client, &AppUpdateClient::current);
        client.check();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(current.isEmpty());
        QVERIFY(!client.release());
        QVERIFY(!client.checking());
    }

    void failedDownloads_data()
    {
        QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<int>("status");
        QTest::newRow("truncated") << installer.left(3) << 200;
        QTest::newRow("oversized") << installer + "extra" << 200;
        QTest::newRow("corrupted") << QByteArray(installer.size(), 'x') << 200;
        QTest::newRow("http-failure") << installer << 500;
    }

    void failedDownloads()
    {
        QFETCH(QByteArray, payload);
        QFETCH(int, status);
        Network network;
        network.responses.enqueue({ QJsonDocument(manifest()).toJson() });
        network.responses.enqueue({ payload, status });
        AppUpdateClient client(&network, feed, "5.1.1.11");
        QSignalSpy found(&client, &AppUpdateClient::available);
        QSignalSpy failed(&client, &AppUpdateClient::downloadFailed);
        QSignalSpy ready(&client, &AppUpdateClient::downloaded);
        client.check();
        QTRY_COMPARE(found.size(), 1);
        client.download();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(ready.isEmpty());
        QVERIFY(client.installerPath().isEmpty());
    }

    void noDowngrade()
    {
        Network network;
        network.responses.enqueue({ QJsonDocument(manifest("5.1.1.10")).toJson() });
        AppUpdateClient client(&network, feed, "5.1.1.11");
        QSignalSpy current(&client, &AppUpdateClient::current);
        client.check();
        QTRY_COMPARE(current.size(), 1);
        QVERIFY(!client.release());
        client.download();
        QCOMPARE(network.requests.size(), 1);
    }

    void destructionCancelsRequest()
    {
        Network network;
        network.responses.enqueue({ QJsonDocument(manifest()).toJson(), 200, 1000 });
        auto *client = new AppUpdateClient(&network, feed, "5.1.1.11");
        client->check();
        QVERIFY(network.lastReply);
        delete client;
        QVERIFY(network.lastReply.isNull());
    }

#ifdef Q_OS_WIN
    void unsignedInstallerIsRejected()
    {
        const auto release = AppRelease::parse(QJsonDocument(manifest()).toJson(), feed);
        QVERIFY(release);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("unsigned.exe");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(installer), installer.size());
        file.close();
        QVERIFY(release->matchesFile(path));
        QCOMPARE(WindowsUpdateInstaller::launch(*release, path), WindowsUpdateInstaller::Result::Untrusted);
    }
#endif
};

QTEST_GUILESS_MAIN(AppUpdatesTest)
#include "testAppUpdates.moc"
