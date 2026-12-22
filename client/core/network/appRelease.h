#pragma once

#include <QDate>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <optional>

struct AppRelease
{
    QString version;
    QString commit;
    QDate date;
    QString description;
    QStringList changes;
    QUrl installer;
    QByteArray sha256;
    qint64 size = 0;

    static std::optional<AppRelease> parse(const QByteArray &json, const QUrl &feed);
    bool newerThan(const QString &currentVersion) const;
    bool matchesFile(const QString &path) const;
};
