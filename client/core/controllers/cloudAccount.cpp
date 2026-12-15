#include "cloudAccount.h"

#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QPointer>
#include <QUrlQuery>
#include <QUuid>
#include <utility>

namespace
{
    const QUrl callback(QStringLiteral("http://127.0.0.1:43828/vpn/callback"));
    const QByteArray profileScope("vpn:profile");
    const QByteArray connectionsScope("vpn:connections:read");

    QUrl serviceUrl(const QString &service)
    {
        if (service == "cloudcompute")
            return QUrl(QStringLiteral("https://app.cloudcompute.ru"));
        if (service == "atmoscompute")
            return QUrl(QStringLiteral("https://app.atmoscompute.com"));
        return {};
    }
}

CloudAccount::CloudAccount(QNetworkAccessManager *network, SessionWriter save, ServerImporter importer, QObject *parent)
    : QObject(parent), m_network(network), m_save(std::move(save)), m_importer(std::move(importer))
{
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    m_network->setTransferTimeout(20000);
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] { failed(tr("Sign-in timed out. Please try again.")); });
}

void CloudAccount::setState(State state, const QString &message)
{
    m_state = state;
    m_message = message;
    emit changed();
}

void CloudAccount::resetFlow()
{
    m_pulling = false;
    m_pullMessage.clear();
    m_missingKeys.clear();
    m_deadline.stop();
    if (m_listener)
        m_listener->close();
    m_listener = nullptr;
    if (m_flow)
        m_flow->deleteLater();
    m_flow = nullptr;
}

void CloudAccount::forget(const QString &message)
{
    if (m_previousFlow) {
        m_previousFlow->deleteLater();
        m_previousFlow = nullptr;
    }
    resetFlow();
    m_session.clear();
    m_save({});
    m_user.clear();
    m_team.clear();
    setState(SignedOut, message);
}

void CloudAccount::failed(const QString &message)
{
    if (m_state == SigningOut) {
        forget(tr("Signed out on this device. Server sign-out could not be confirmed."));
        return;
    }
    if (m_previousFlow) {
        resumePreviousSession(message);
        return;
    }
    resetFlow();
    m_user.clear();
    m_team.clear();
    setState(hasSession() ? Retry : SignedOut, message);
}

void CloudAccount::resumePreviousSession(const QString &message)
{
    resetFlow();
    m_flow = std::exchange(m_previousFlow, nullptr);
    m_scope = profileScope;
    m_pullMessage = message;
    setState(SignedIn);
    if (m_flow->expirationAt().isValid() && m_flow->expirationAt() <= QDateTime::currentDateTimeUtc()) {
        setState(Loading, tr("Refreshing account…"));
        m_flow->refreshTokens();
    }
}

void CloudAccount::createFlow(const QString &service)
{
    resetFlow();
    m_service = service;
    m_origin = serviceUrl(service);
    auto *flow = new QOAuth2AuthorizationCodeFlow(m_network, this);
    m_flow = flow;
    flow->setAuthorizationUrl(m_origin.resolved(QUrl("/oauth/authorize")));
    flow->setTokenUrl(m_origin.resolved(QUrl("/vpn-desktop/oauth/token")));
    m_scope = m_session.value("scope").toByteArray() == connectionsScope ? connectionsScope : profileScope;
    flow->setRequestedScopeTokens({ m_scope });
    m_autoPull = true;
    flow->setPkceMethod(QOAuth2AuthorizationCodeFlow::PkceMethod::S256);
    connect(flow, &QAbstractOAuth::authorizeWithBrowser, this, [this, flow](const QUrl &url) {
        if (m_flow == flow && !QDesktopServices::openUrl(url))
            failed(tr("Could not open the browser for sign-in."));
    });
    connect(flow, &QAbstractOAuth2::serverReportedErrorOccurred, this, [this, flow](const QString &error) {
        if (m_flow != flow)
            return;
        if (!m_previousFlow && m_state != SigningOut && (error == "invalid_grant" || error == "invalid_client"))
            forget(tr("Please sign in again."));
        else
            failed(error == "access_denied" ? tr("Sign-in was declined.")
                                            : tr("The account service could not complete sign-in."));
    });
    connect(flow, &QAbstractOAuth::requestFailed, this, [this, flow] {
        if (m_flow == flow)
            failed(tr("Could not complete sign-in. Check your connection and try again."));
    });
    connect(flow, &QAbstractOAuth::granted, this, [this, flow] {
        if (m_flow != flow)
            return;
        m_deadline.stop();
        if (m_listener)
            m_listener->close();
        if (m_state == SigningOut) {
            revoke();
            return;
        }
        if (flow->token().isEmpty() || flow->refreshToken().isEmpty()) {
            failed(tr("The account service returned an incomplete session."));
            return;
        }
        if (m_previousFlow) {
            m_previousFlow->deleteLater();
            m_previousFlow = nullptr;
        }
        m_session = { { "scope", QString::fromLatin1(m_scope) },
                      { "service", m_service },
                      { "clientId", flow->clientIdentifier() },
                      { "refresh", flow->refreshToken() } };
        m_save(m_session);
        requestProfile();
    });
    connect(flow, &QAbstractOAuth2::accessTokenAboutToExpire, this, [this, flow] {
        if (m_flow == flow && m_state == SignedIn) {
            m_autoPull = m_pulling;
            m_pulling = false;
            setState(Loading, tr("Refreshing account…"));
            flow->refreshTokens();
        }
    });
}

void CloudAccount::signIn(const QString &service)
{
    if (busy() || hasSession() || serviceUrl(service).isEmpty())
        return;
    discover(service, false);
}

void CloudAccount::discover(const QString &service, bool upgrade)
{
    if (upgrade) {
        m_previousFlow = std::exchange(m_flow, nullptr);
        m_listener = nullptr;
    }
    createFlow(service);
    const QPointer<QOAuth2AuthorizationCodeFlow> flow(m_flow);
    setState(SigningIn, tr("Connecting to the account service…"));
    auto *reply = m_network->get(QNetworkRequest(m_origin.resolved(QUrl("/vpn-desktop/auth/config"))));
    connect(reply, &QNetworkReply::finished, this, [this, flow, reply] {
        reply->deleteLater();
        if (!flow || m_flow != flow)
            return;
        const auto config = QJsonDocument::fromJson(reply->readAll()).object();
        const QString clientId = config.value("client_id").toString();
        if (reply->error() != QNetworkReply::NoError || clientId.isEmpty()
            || config.value("scope").toString().toUtf8() != profileScope
            || QUrl(config.value("redirect_uri").toString()) != callback
            || QUrl(config.value("authorization_endpoint").toString()) != flow->authorizationUrl()
            || QUrl(config.value("token_endpoint").toString()) != flow->tokenUrl()) {
            failed(tr("Sign-in is unavailable for this service."));
            return;
        }
        const bool offersConnections = config.value("connections_scope").toString().toLatin1() == connectionsScope;
        if (m_previousFlow && !offersConnections) {
            failed(tr("This service does not yet offer VPN connection imports."));
            return;
        }
        m_scope = offersConnections ? connectionsScope : profileScope;
        flow->setRequestedScopeTokens({ m_scope });
        beginBrowser(clientId);
    });
}

void CloudAccount::beginBrowser(const QString &clientId)
{
    m_listener = new QOAuthHttpServerReplyHandler(QHostAddress(QHostAddress::LocalHost), callback.port(), m_flow);
    m_listener->setCallbackPath(callback.path());
    m_listener->setCallbackHost(callback.host());
    m_listener->setCallbackText(tr("Return to the VPN app to finish signing in."));
    if (!m_listener->isListening() || QUrl(m_listener->callback()) != callback) {
        failed(tr("The local sign-in port is in use. Close the other sign-in window and try again."));
        return;
    }
    m_flow->setReplyHandler(m_listener);
    m_flow->setClientIdentifier(clientId);
    m_flow->setState(QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128));
    m_deadline.start(300000);
    setState(SigningIn, tr("Continue in your browser."));
    m_flow->grant();
}

void CloudAccount::requestProfile()
{
    const QPointer<QOAuth2AuthorizationCodeFlow> flow(m_flow);
    setState(Loading, tr("Loading your account…"));
    QNetworkRequest request(m_origin.resolved(QUrl("/vpn-desktop/api/session")));
    request.setRawHeader("Authorization", "Bearer " + flow->token().toUtf8());
    auto *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, flow, reply] {
        reply->deleteLater();
        if (!flow || m_flow != flow || m_state == SigningOut)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 || status == 403) {
            forget(tr("This account session is no longer available. Please sign in again."));
            return;
        }
        const auto profile = QJsonDocument::fromJson(reply->readAll()).object();
        const QString user = profile.value("user").toObject().value("name").toString();
        const QString team = profile.value("team").toObject().value("name").toString();
        if (reply->error() != QNetworkReply::NoError || status != 200 || user.isEmpty() || team.isEmpty()) {
            failed(tr("Could not load your account. Check your connection and try again."));
            return;
        }
        m_user = user;
        m_team = team;
        setState(SignedIn);
        if (m_autoPull && m_scope == connectionsScope) {
            m_autoPull = false;
            refreshServers();
        }
    });
}

void CloudAccount::refreshServers()
{
    if (!signedIn() || m_pulling)
        return;
    if (m_scope != connectionsScope) {
        discover(m_service, true);
        return;
    }

    ++m_pullRun;
    m_pulling = true;
    m_added = m_existing = 0;
    m_invalidProfiles.clear();
    m_missingKeys.clear();
    m_pullMessage = tr("Checking cloud servers…");
    emit changed();
    requestServers(0);
}

void CloudAccount::requestServers(quint64 after)
{
    QUrl url = m_origin.resolved(QUrl("/vpn-desktop/api/servers"));
    if (after)
        url.setQuery(QUrlQuery({ { "after", QString::number(after) } }));
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Authorization", "Bearer " + m_flow->token().toUtf8());
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    const quint64 run = m_pullRun;
    auto *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, run, after, reply] {
        reply->deleteLater();
        if (!m_pulling || run != m_pullRun || !signedIn())
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 403) {
            finishPull(tr("You do not have access to this team’s VPN connections."));
            return;
        }
        if (reply->error() != QNetworkReply::NoError || status != 200) {
            finishPull(tr("Could not finish refreshing. Try Refresh again."));
            return;
        }

        const auto page = QJsonDocument::fromJson(reply->readAll()).object();
        const auto rows = page.value("servers");
        const auto next = page.value("next_after");
        if (!rows.isArray() || next.isUndefined() || (!next.isNull() && !next.isString())) {
            finishPull(tr("The service returned an invalid server list."));
            return;
        }
        quint64 lastId = after;
        const auto servers = rows.toArray();
        for (const auto &value : servers) {
            const auto row = value.toObject();
            const auto id = row.value("id").toString();
            const auto name = row.value("name").toString();
            const auto profile = row.value("profile");
            const auto number = id.toULongLong();
            if (number <= lastId || QString::number(number) != id || name.isEmpty()
                || (!profile.isNull() && !profile.isObject())) {
                finishPull(tr("The service returned an invalid server list."));
                return;
            }
            lastId = number;
            switch (m_importer(m_origin, id, name, profile.toObject())) {
            case cloudServerImport::Result::Added: ++m_added; break;
            case cloudServerImport::Result::Existing: ++m_existing; break;
            case cloudServerImport::Result::NoKey: m_missingKeys.append(name); break;
            case cloudServerImport::Result::Invalid: m_invalidProfiles.append(name); break;
            }
        }

        if (next.isNull()) {
            finishPull();
            return;
        }
        const auto cursor = next.toString().toULongLong();
        if (cursor <= after || cursor < lastId || QString::number(cursor) != next.toString()) {
            finishPull(tr("The service returned an invalid server list."));
            return;
        }
        requestServers(cursor);
    });
}

void CloudAccount::finishPull(const QString &error)
{
    m_pulling = false;
    QStringList lines;
    if (!error.isEmpty())
        lines.append(error);
    if (m_added || m_existing || !m_missingKeys.isEmpty() || !m_invalidProfiles.isEmpty()) {
        lines.append(tr("Added %1 · Already saved %2").arg(m_added).arg(m_existing));
        if (!m_missingKeys.isEmpty())
            lines.append(tr("No saved connection key for %1.").arg(m_missingKeys.join(", ")));
        if (!m_invalidProfiles.isEmpty())
            lines.append(tr("Could not import %1.").arg(m_invalidProfiles.join(", ")));
    } else if (error.isEmpty()) {
        lines.append(tr("No Amnezia servers in this team."));
    }
    m_pullMessage = lines.join('\n');
    emit changed();
}

void CloudAccount::restore(const QVariantMap &session)
{
    if (m_state != SignedOut || session.isEmpty())
        return;
    if (serviceUrl(session.value("service").toString()).isEmpty() || session.value("clientId").toString().isEmpty()
        || session.value("refresh").toString().isEmpty()) {
        forget();
        return;
    }
    m_session = session;
    retry();
}

void CloudAccount::retry()
{
    if (busy() || !hasSession())
        return;
    createFlow(m_session.value("service").toString());
    m_flow->setClientIdentifier(m_session.value("clientId").toString());
    m_flow->setRefreshToken(m_session.value("refresh").toString());
    setState(Loading, tr("Loading your account…"));
    m_flow->refreshTokens();
}

void CloudAccount::cancel()
{
    if (!canCancel())
        return;
    if (m_previousFlow)
        resumePreviousSession();
    else
        forget();
}

void CloudAccount::signOut()
{
    if (!hasSession() || m_state == SigningOut)
        return;
    if (m_previousFlow)
        resumePreviousSession();
    if (!m_flow) {
        createFlow(m_session.value("service").toString());
        m_flow->setClientIdentifier(m_session.value("clientId").toString());
        m_flow->setRefreshToken(m_session.value("refresh").toString());
    }
    m_pulling = false;
    m_pullMessage.clear();
    m_save({});
    m_user.clear();
    m_team.clear();
    setState(SigningOut, tr("Signing out…"));
    if (m_flow->status() == QAbstractOAuth::Status::RefreshingToken)
        return;
    if (m_flow->token().isEmpty())
        m_flow->refreshTokens();
    else
        revoke();
}

void CloudAccount::revoke()
{
    const QPointer<QOAuth2AuthorizationCodeFlow> flow(m_flow);
    QNetworkRequest request(m_origin.resolved(QUrl("/vpn-desktop/api/session")));
    request.setRawHeader("Authorization", "Bearer " + flow->token().toUtf8());
    auto *reply = m_network->deleteResource(request);
    connect(reply, &QNetworkReply::finished, this, [this, flow, reply] {
        reply->deleteLater();
        if (!flow || m_flow != flow)
            return;
        if (reply->error() == QNetworkReply::NoError)
            forget();
        else
            failed({});
    });
}
