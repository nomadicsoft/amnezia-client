#include "cloudAccount.h"

#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QPointer>
#include <QUuid>
#include <utility>

namespace
{
    const QUrl callback(QStringLiteral("http://127.0.0.1:43828/vpn/callback"));
    const QByteArray scope("vpn:profile");

    QUrl serviceUrl(const QString &service)
    {
        if (service == "cloudcompute")
            return QUrl(QStringLiteral("https://app.cloudcompute.ru"));
        if (service == "atmoscompute")
            return QUrl(QStringLiteral("https://app.atmoscompute.com"));
        return {};
    }
}

CloudAccount::CloudAccount(QNetworkAccessManager *network, SessionWriter save, QObject *parent)
    : QObject(parent), m_network(network), m_save(std::move(save))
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
    resetFlow();
    m_user.clear();
    m_team.clear();
    setState(hasSession() ? Retry : SignedOut, message);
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
    flow->setRequestedScopeTokens({ scope });
    flow->setPkceMethod(QOAuth2AuthorizationCodeFlow::PkceMethod::S256);
    connect(flow, &QAbstractOAuth::authorizeWithBrowser, this, [this, flow](const QUrl &url) {
        if (m_flow == flow && !QDesktopServices::openUrl(url))
            failed(tr("Could not open the browser for sign-in."));
    });
    connect(flow, &QAbstractOAuth2::serverReportedErrorOccurred, this, [this, flow](const QString &error) {
        if (m_flow != flow)
            return;
        if (m_state != SigningOut && (error == "invalid_grant" || error == "invalid_client"))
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
        m_session = { { "service", m_service },
                      { "clientId", flow->clientIdentifier() },
                      { "refresh", flow->refreshToken() } };
        m_save(m_session);
        requestProfile();
    });
    connect(flow, &QAbstractOAuth2::accessTokenAboutToExpire, this, [this, flow] {
        if (m_flow == flow && m_state == SignedIn) {
            setState(Loading, tr("Refreshing account…"));
            flow->refreshTokens();
        }
    });
}

void CloudAccount::signIn(const QString &service)
{
    if (busy() || hasSession() || serviceUrl(service).isEmpty())
        return;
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
            || config.value("scope").toString().toUtf8() != scope
            || QUrl(config.value("redirect_uri").toString()) != callback
            || QUrl(config.value("authorization_endpoint").toString()) != flow->authorizationUrl()
            || QUrl(config.value("token_endpoint").toString()) != flow->tokenUrl()) {
            failed(tr("Sign-in is unavailable for this service."));
            return;
        }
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
    });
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
    if (canCancel())
        forget();
}

void CloudAccount::signOut()
{
    if (!hasSession() || m_state == SigningOut)
        return;
    if (!m_flow) {
        createFlow(m_session.value("service").toString());
        m_flow->setClientIdentifier(m_session.value("clientId").toString());
        m_flow->setRefreshToken(m_session.value("refresh").toString());
    }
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
