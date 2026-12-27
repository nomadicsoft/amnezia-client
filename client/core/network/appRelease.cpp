#include "appRelease.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QVersionNumber>

namespace
{
    bool validVersion(const QString &version)
    {
        static const QRegularExpression pattern(QStringLiteral("^(0|[1-9][0-9]{0,4})(\\.(0|[1-9][0-9]{0,4})){3}$"));
        if (!pattern.match(version).hasMatch())
            return false;
        for (const auto part : version.split('.')) {
            if (part.toUInt() > 65535)
                return false;
        }
        return true;
    }
}

std::optional<AppRelease> AppRelease::parse(const QByteArray &json, const QUrl &feed, Delivery delivery)
{
    if (json.size() > 65536 || feed.scheme() != "https" || feed.host().isEmpty() || !feed.userInfo().isEmpty()
        || feed.hasQuery() || feed.hasFragment())
        return std::nullopt;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json, &error);
    const auto object = document.object();
    const bool manual = delivery == Delivery::ManualDownload;
    if (error.error != QJsonParseError::NoError || !document.isObject() || object.value("schema").toInt() != 1
        || object.value("product") != "AtmosVPN" || object.value("platform") != "windows-x64"
        || object.value("channel") != (manual ? "manual" : "stable"))
        return std::nullopt;

    AppRelease release;
    release.delivery = delivery;
    release.version = object.value("version").toString();
    release.commit = object.value("commit").toString();
    release.date = QDate::fromString(object.value("releaseDate").toString(), Qt::ISODate);
    release.description = object.value("description").toString();
    const auto artifact = object.value("installer").toObject();
    release.installer = QUrl(artifact.value("url").toString(), QUrl::StrictMode);
    const auto hash = artifact.value("sha256").toString();
    release.size = artifact.value("size").toInteger();
    static const QRegularExpression digest(QStringLiteral("^[a-fA-F0-9]{64}$"));
    static const QRegularExpression commit(QStringLiteral("^[a-f0-9]{40}$"));
    const auto directory = (manual ? QStringLiteral("manual/") : QStringLiteral("releases/")) + release.version + '/';
    const auto expected =
            feed.resolved(QUrl(directory + QStringLiteral("AtmosVPN_%1_windows_x64.exe").arg(release.version)));
    if (!validVersion(release.version) || !commit.match(release.commit).hasMatch() || !release.date.isValid()
        || !digest.match(hash).hasMatch() || artifact.value("size").toDouble(-1) != double(release.size)
        || release.size < 1 || release.size > 2LL * 1024 * 1024 * 1024 || !release.installer.isValid()
        || release.installer != expected || release.installer.hasQuery() || release.installer.hasFragment()
        || !release.installer.userInfo().isEmpty())
        return std::nullopt;
    if (manual) {
        release.downloadPage = QUrl(object.value("downloadPage").toString(), QUrl::StrictMode);
        if (!release.downloadPage.isValid() || release.downloadPage != feed.resolved(QUrl(directory + "index.html")))
            return std::nullopt;
    }
    release.sha256 = QByteArray::fromHex(hash.toLatin1());
    for (const auto &item : object.value("changes").toArray()) {
        if (item.isString() && !item.toString().isEmpty())
            release.changes.append(item.toString());
    }
    return release;
}

bool AppRelease::newerThan(const QString &currentVersion) const
{
    return validVersion(currentVersion)
            && QVersionNumber::compare(QVersionNumber::fromString(version), QVersionNumber::fromString(currentVersion))
            > 0;
}

bool AppRelease::matchesFile(const QString &path) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != size)
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) && hash.result() == sha256;
}
