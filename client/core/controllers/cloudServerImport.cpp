#include "cloudServerImport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include "core/controllers/selfhosted/importController.h"

namespace
{
    QJsonObject awgPeer(const QJsonObject &container)
    {
        const auto last = container.value("awg").toObject().value("last_config").toString();
        return QJsonDocument::fromJson(last.toUtf8()).object();
    }

    bool hasPeer(const QJsonObject &server, const QJsonObject &peer)
    {
        const auto containers = server.value("containers").toArray();
        for (const auto &container : containers) {
            const auto local = awgPeer(container.toObject());
            if (local.value("server_pub_key") == peer.value("server_pub_key")
                && local.value("hostName").toString(server.value("hostName").toString())
                        == peer.value("hostName").toString()
                && local.value("port").toVariant().toString() == peer.value("port").toVariant().toString())
                return true;
        }
        return false;
    }
}

cloudServerImport::Result cloudServerImport::append(const QUrl &origin, const QString &deploymentId,
                                                    const QString &name, const QJsonObject &profile,
                                                    ImportController &importer, SecureServersRepository &servers,
                                                    SecureQSettings &settings, QString &localId)
{
    localId.clear();
    const QUuid urlNamespace(QStringLiteral("6ba7b811-9dad-11d1-80b4-00c04fd430c8"));
    const auto id = QUuid::createUuidV5(urlNamespace, origin.resolved(QUrl("/vps/" + deploymentId)).toEncoded())
                            .toString(QUuid::WithoutBraces);
    const QString alias = "CloudAccount/imports/" + id;
    const auto aliasId = settings.value(alias).toString();
    if (servers.serverJsonById(id)) {
        localId = id;
        return Result::Existing;
    }
    if (!aliasId.isEmpty() && servers.serverJsonById(aliasId)) {
        localId = aliasId;
        return Result::Existing;
    }
    if (profile.isEmpty())
        return Result::NoKey;

    const auto containers = profile.value("containers").toArray();
    const auto container = containers.isEmpty() ? QJsonObject() : containers.first().toObject();
    const auto peer = awgPeer(container);
    if (profile.value("defaultContainer").toString() != "amnezia-awg" || containers.size() != 1
        || container.value("container").toString() != "amnezia-awg"
        || !container.value("awg").toObject().value("isThirdPartyConfig").toBool() || profile.contains("password")
        || profile.contains("userName") || peer.value("server_pub_key").toString().isEmpty()
        || peer.value("hostName").toString().isEmpty() || peer.value("port").toVariant().toInt() <= 0
        || peer.value("client_priv_key").toString().isEmpty() || peer.value("config").toString().isEmpty())
        return Result::Invalid;

    auto parsed =
            importer.extractConfigFromData(QString::fromUtf8(QJsonDocument(profile).toJson(QJsonDocument::Compact)));
    if (parsed.errorCode != ErrorCode::NoError || !parsed.maliciousWarningText.isEmpty()
        || serverConfigUtils::configTypeFromJson(parsed.config) != serverConfigUtils::ConfigType::Native)
        return Result::Invalid;

    for (const auto &candidate : servers.orderedServerIds()) {
        const auto local = servers.serverJsonById(candidate);
        if (local && hasPeer(*local, peer)) {
            localId = candidate;
            settings.setValue(alias, localId);
            return Result::Existing;
        }
    }

    parsed.config.insert("description", name);
    servers.addServer(id, parsed.config, serverConfigUtils::ConfigType::Native);
    if (!servers.serverJsonById(id))
        return Result::Invalid;
    localId = id;
    return Result::Added;
}
