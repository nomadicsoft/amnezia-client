#include "appUpdateClient.h"

#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <memory>
#include <utility>

namespace
{
    QNetworkRequest requestFor(const QUrl &url)
    {
        QNetworkRequest request(url);
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setRawHeader("Cache-Control", "no-cache");
        return request;
    }

    bool successful(const QNetworkReply *reply)
    {
        return reply->error() == QNetworkReply::NoError
                && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    }
}

AppUpdateClient::AppUpdateClient(QNetworkAccessManager *network, QUrl feed, QString currentVersion, QObject *parent)
    : QObject(parent), m_network(network), m_feed(std::move(feed)), m_currentVersion(std::move(currentVersion))
{
}

AppUpdateClient::~AppUpdateClient()
{
    for (const auto &reply : { m_check, m_download }) {
        if (reply) {
            reply->disconnect(this);
            reply->abort();
            delete reply.data();
        }
    }
}

void AppUpdateClient::preserveInstaller()
{
    m_directory.setAutoRemove(false);
}

const std::optional<AppRelease> &AppUpdateClient::release() const
{
    return m_release;
}

bool AppUpdateClient::checking() const
{
    return m_check;
}

QString AppUpdateClient::installerPath() const
{
    return m_ready && m_directory.isValid() ? m_directory.filePath("AtmosVPN-installer.exe") : QString();
}

void AppUpdateClient::check()
{
    if (m_check || m_download)
        return;
    if (m_feed.scheme() != "https" || m_feed.host().isEmpty()) {
        emit checkFailed();
        return;
    }
    checkFeed(m_feed, AppRelease::Delivery::SignedInstaller);
}

void AppUpdateClient::checkFeed(const QUrl &feed, AppRelease::Delivery delivery)
{
    const bool wasChecking = checking();
    auto *reply = m_network->get(requestFor(feed));
    m_check = reply;
    if (!wasChecking)
        emit checkingChanged();
    auto data = std::make_shared<QByteArray>();
    reply->setReadBufferSize(65537);
    connect(reply, &QNetworkReply::readyRead, this, [reply, data] {
        data->append(reply->readAll());
        if (data->size() > 65536)
            reply->abort();
    });
    QTimer::singleShot(30000, reply, [reply] { reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, feed, delivery] {
        data->append(reply->readAll());
        reply->deleteLater();
        const bool missing = reply->error() == QNetworkReply::ContentNotFoundError
                && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404;
        if (missing && delivery == AppRelease::Delivery::SignedInstaller) {
            checkFeed(m_feed.resolved(QUrl("manual.json")), AppRelease::Delivery::ManualDownload);
            return;
        }
        m_check.clear();
        emit checkingChanged();
        if (missing) {
            m_release.reset();
            m_ready = false;
            emit feedUnavailable();
            return;
        }
        const auto candidate = successful(reply) ? AppRelease::parse(*data, feed, delivery) : std::nullopt;
        if (!candidate) {
            emit checkFailed();
            return;
        }
        if (!candidate->newerThan(m_currentVersion)) {
            m_release.reset();
            m_ready = false;
            emit current();
            return;
        }
        if (!m_release || candidate->sha256 != m_release->sha256 || candidate->version != m_release->version
            || candidate->delivery != m_release->delivery)
            m_ready = false;
        m_release = candidate;
        emit available();
    });
}

void AppUpdateClient::download()
{
    if (m_download || m_check)
        return;
    if (!m_release || m_release->delivery != AppRelease::Delivery::SignedInstaller || !m_directory.isValid()) {
        emit downloadFailed();
        return;
    }
    m_ready = false;
    const auto release = *m_release;
    auto file = std::make_shared<QFile>(m_directory.filePath("AtmosVPN-installer.exe"));
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit downloadFailed();
        return;
    }
    auto *reply = m_network->get(requestFor(release.installer));
    m_download = reply;
    reply->setReadBufferSize(256 * 1024);
    auto writeOk = std::make_shared<bool>(true);
    const auto save = [reply, file, writeOk, release] {
        const auto bytes = reply->readAll();
        if (bytes.isEmpty())
            return;
        if (file->size() + bytes.size() > release.size || file->write(bytes) != bytes.size()) {
            *writeOk = false;
            reply->abort();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, save);
    QTimer::singleShot(15 * 60 * 1000, reply, [reply] { reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, writeOk, save, release] {
        save();
        const bool flushed = file->flush();
        file->close();
        m_download.clear();
        reply->deleteLater();
        if (!successful(reply) || !*writeOk || !flushed || !release.matchesFile(file->fileName())) {
            file->remove();
            emit downloadFailed();
            return;
        }
        m_ready = true;
        emit downloaded();
    });
    emit downloading();
}
