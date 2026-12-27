#pragma once

#include <QFile>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTemporaryDir>

#include "appRelease.h"

class AppUpdateClient : public QObject
{
    Q_OBJECT
public:
    AppUpdateClient(QNetworkAccessManager *network, QUrl feed, QString currentVersion, QObject *parent = nullptr);
    ~AppUpdateClient() override;
    void check();
    void download();
    const std::optional<AppRelease> &release() const;
    QString installerPath() const;
    bool checking() const;
    void preserveInstaller();

signals:
    void checkingChanged();
    void available();
    void current();
    void feedUnavailable();
    void checkFailed();
    void downloading();
    void downloaded();
    void downloadFailed();

private:
    void checkFeed(const QUrl &feed, AppRelease::Delivery delivery);

    QNetworkAccessManager *m_network;
    QUrl m_feed;
    QString m_currentVersion;
    QPointer<QNetworkReply> m_check;
    QPointer<QNetworkReply> m_download;
    std::optional<AppRelease> m_release;
    QTemporaryDir m_directory;
    bool m_ready = false;
};
