#pragma once

#include <QDate>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <optional>

struct AppRelease
{
    enum class Delivery {
        SignedInstaller,
        ManualDownload
    };

    Delivery delivery = Delivery::SignedInstaller;
    QString version;
    QString commit;
    QDate date;
    QString description;
    QStringList changes;
    QUrl installer;
    QUrl downloadPage;
    QByteArray sha256;
    qint64 size = 0;

    static std::optional<AppRelease> parse(const QByteArray &json, const QUrl &feed,
                                           Delivery delivery = Delivery::SignedInstaller);
    bool newerThan(const QString &currentVersion) const;
    bool matchesFile(const QString &path) const;
};
