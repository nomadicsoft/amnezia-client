#include "core/controllers/cloudServerImport.h"
#include "core/controllers/selfhosted/importController.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>
#include <QUuid>

namespace
{
    QJsonObject profile(const QString &host, const QString &key)
    {
        const QJsonObject peer { { "hostName", host },
                                 { "server_pub_key", key },
                                 { "client_priv_key", "fixture" },
                                 { "port", 39743 },
                                 { "config", "[Interface]\nPrivateKey = fixture\n[Peer]\n" },
                                 { "protocol_version", "3.1" } };
        const QJsonObject awg { { "last_config", QString::fromUtf8(QJsonDocument(peer).toJson()) },
                                { "isThirdPartyConfig", true },
                                { "protocol_version", "3.1" } };
        return { { "hostName", host },
                 { "defaultContainer", "amnezia-awg" },
                 { "containers", QJsonArray { QJsonObject { { "container", "amnezia-awg" }, { "awg", awg } } } } };
    }
}

class TestCloudServerImport : public QObject
{
    Q_OBJECT
private slots:
    void preservesExistingServersAndSelectionAcrossRestarts()
    {
        using cloudServerImport::Result;
        const QString org = "AmneziaPullTest-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QUrl origin("https://app.atmoscompute.com");
        auto manual = profile("203.0.113.7", "manual-peer");
        manual.insert("description", "My manual name");
        const auto fresh = profile("203.0.113.8", "another-peer");
        QString localId;
        QString manualId;
        QString addedId;
        QJsonObject saved;
        {
            SecureQSettings settings(org, "client", nullptr, false);
            SecureServersRepository servers(&settings);
            ImportController importer(&servers, nullptr);
            manualId = servers.addServer({ }, manual, serverConfigUtils::Native);
            const auto original = servers.serverJsonById(manualId).value();
            QSignalSpy added(&servers, &SecureServersRepository::serverAdded);
            QSignalSpy edited(&servers, &SecureServersRepository::serverEdited);
            QSignalSpy removed(&servers, &SecureServersRepository::serverRemoved);
            QSignalSpy switched(&servers, &SecureServersRepository::defaultServerChanged);
            QSignalSpy selected(&importer, &ImportController::importFinished);
            QCOMPARE(cloudServerImport::append(origin, "10", "Cloud name", manual, importer, servers, settings, localId),
                     Result::Existing);
            QCOMPARE(localId, manualId);
            QCOMPARE(cloudServerImport::append(origin, "11", "New server", fresh, importer, servers, settings, localId),
                     Result::Added);
            QCOMPARE(cloudServerImport::append(origin, "12", "Pending", { }, importer, servers, settings, localId),
                     Result::NoKey);
            auto invalid = fresh;
            invalid.insert("password", "fixture");
            QCOMPARE(cloudServerImport::append(origin, "13", "Admin", invalid, importer, servers, settings, localId),
                     Result::Invalid);
            QCOMPARE(added.count(), 1);
            QCOMPARE(edited.count(), 0);
            QCOMPARE(removed.count(), 0);
            QCOMPARE(switched.count(), 0);
            QCOMPARE(selected.count(), 0);
            QCOMPARE(servers.defaultServerId(), manualId);
            QCOMPARE(servers.serverJsonById(manualId).value(), original);
            addedId = servers.serverIdAt(1);
            saved = servers.serverJsonById(addedId).value();
            QCOMPARE(saved.value("description").toString(), "New server");
            QCOMPARE(servers.serverKind(addedId), serverConfigUtils::Native);
            QCOMPARE(saved.value("containers")
                             .toArray()
                             .first()
                             .toObject()
                             .value("awg")
                             .toObject()
                             .value("protocol_version")
                             .toString(),
                     "3.1");
        }
        SecureQSettings settings(org, "client", nullptr, false);
        SecureServersRepository reopened(&settings);
        ImportController importer(&reopened, nullptr);
        QCOMPARE(cloudServerImport::append(origin, "10", "Renamed", fresh, importer, reopened, settings, localId),
                 Result::Existing);
        QCOMPARE(cloudServerImport::append(origin, "11", "Changed", manual, importer, reopened, settings, localId),
                 Result::Existing);
        QCOMPARE(reopened.serverJsonById(addedId).value(), saved);
        QCOMPARE(reopened.serversCount(), 2);
        QCOMPARE(reopened.defaultServerId(), manualId);
        const QUrl other("https://app.cloudcompute.ru");
        QCOMPARE(cloudServerImport::append(other, "11", "Other service", profile("203.0.113.9", "third-peer"), importer,
                                           reopened, settings, localId),
                 Result::Added);
        settings.clearSettings();
    }
};

QTEST_GUILESS_MAIN(TestCloudServerImport)
#include "testCloudServerImport.moc"
