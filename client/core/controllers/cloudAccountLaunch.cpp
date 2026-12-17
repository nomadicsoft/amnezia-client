#include "cloudAccount.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QOAuth2AuthorizationCodeFlow>
#include <QRegularExpression>
#include <QUuid>

namespace
{
    bool validId(const QString &id)
    {
        const auto n = id.toULongLong();
        return n > 0 && QString::number(n) == id;
    }

    bool nonnegativeNumber(const QJsonValue &value)
    {
        bool ok = false;
        const double number = value.toVariant().toDouble(&ok);
        return (value.isString() || value.isDouble()) && ok && qIsFinite(number) && number >= 0;
    }
}

void CloudAccount::setLaunchState(const QString &phase, const QString &message)
{
    m_launchPhase = phase;
    m_launchMessage = message;
    emit launchChanged();
}

void CloudAccount::suspendLaunch()
{
    ++m_launchRun;
    m_launchPoll.stop();
    m_orderId.clear();
    m_launchIdentity.clear();
    m_launchOffers.clear();
    setLaunchState("idle");
}

void CloudAccount::storeLaunchIntent(const QVariantMap &intent)
{
    if (intent.isEmpty())
        m_session.remove("launchIntent");
    else
        m_session.insert("launchIntent", intent);
    m_save(m_session);
}

void CloudAccount::resumeLaunch(const QJsonObject &identity)
{
    if (validId(identity.value("team_id").toString()) && validId(identity.value("user_id").toString()))
        m_launchIdentity = identity.toVariantMap();

    const auto intent = m_session.value("launchIntent").toMap();
    if (intent.isEmpty())
        return;
    if (m_launchIdentity.isEmpty() || m_launchIdentity != intent.value("owner").toMap()) {
        storeLaunchIntent({ });
        return;
    }
    m_billingMode = intent.value("payload").toMap().value("billing_mode").toString();
    m_orderId = intent.value("id").toString();
    if (intent.contains("id"))
        setLaunchState("tracking", tr("Checking server setup…"));
    else
        setLaunchState("uncertain", tr("The order was not confirmed. Retry the same order to check it."));
}

QUrl CloudAccount::orderUrl() const
{
    return validId(m_orderId)
            ? m_origin.resolved(QUrl(QStringLiteral("/vps/%1?section=application#application").arg(m_orderId)))
            : launchUrl();
}

QNetworkRequest CloudAccount::launchRequest(const QString &path) const
{
    QNetworkRequest request(m_origin.resolved(QUrl("/vpn-desktop/api/" + path)));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Authorization", "Bearer " + m_flow->token().toUtf8());
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    return request;
}

bool CloudAccount::validOffer(const QJsonObject &offer, bool hourly)
{
    static const QRegularExpression quote("^[a-f0-9]{64}$");
    static const QRegularExpression currency("^[A-Z]{3}$");
    const auto terms = offer.value("ongoing").toObject();
    if (offer.value("region").toString().isEmpty() || offer.value("label").toString().isEmpty()
        || !quote.match(offer.value("quote").toString()).hasMatch()
        || !currency.match(offer.value("currency").toString()).hasMatch()
        || !nonnegativeNumber(offer.value("amount_required_minor")) || !offer.value("affordable").isBool()
        || terms.value("period").toString() != (hourly ? "usage" : "calendar_month"))
        return false;
    if (terms.contains("transfer") && !nonnegativeNumber(terms.value("transfer").toObject().value("outbound_per_gb")))
        return false;
    return !hourly
            || (nonnegativeNumber(terms.value("hourly_rate_minor"))
                && nonnegativeNumber(terms.value("minimum_charge_minor"))
                && nonnegativeNumber(terms.value("minimum_seconds"))
                && nonnegativeNumber(terms.value("billing_unit_seconds")));
}

void CloudAccount::loadLaunchOffers(const QString &mode)
{
    if (!launchAuthorized() || m_session.contains("launchIntent")
        || (mode != "pay_as_you_go" && mode != "prepaid_monthly"))
        return;
    const quint64 run = ++m_launchRun;
    m_billingMode = mode;
    m_launchOffers.clear();
    setLaunchState("loading", tr("Loading locations and prices…"));
    auto *reply = m_network->get(launchRequest("server-options?billing_mode=" + mode));
    connect(reply, &QNetworkReply::finished, this, [this, reply, run, mode] {
        reply->deleteLater();
        if (m_launchRun != run || !launchAuthorized())
            return;
        const auto rows = QJsonDocument::fromJson(reply->readAll()).object().value("options");
        if (reply->error() != QNetworkReply::NoError || !rows.isArray()) {
            setLaunchState("error", tr("Could not load locations and prices."));
            return;
        }
        QVariantList offers;
        for (const auto &row : rows.toArray()) {
            if (!validOffer(row.toObject(), mode == "pay_as_you_go")) {
                setLaunchState("error", tr("Could not load locations and prices."));
                return;
            }
            offers.append(row.toObject().toVariantMap());
        }
        m_launchOffers = offers;
        setLaunchState("choose", offers.isEmpty() ? tr("No locations available for this billing period.") : QString());
    });
}

void CloudAccount::createServer(int offerIndex)
{
    if (!launchAuthorized() || m_launchPhase != "choose" || m_session.contains("launchIntent") || offerIndex < 0
        || offerIndex >= m_launchOffers.size())
        return;
    const auto offer = m_launchOffers.at(offerIndex).toMap();
    if (!offer.value("affordable").toBool())
        return;
    const QVariantMap payload { { "region", offer.value("region") },
                                { "quote", offer.value("quote") },
                                { "billing_mode", m_billingMode },
                                { "idempotency_key", QUuid::createUuid().toString(QUuid::WithoutBraces) } };
    storeLaunchIntent({ { "owner", m_launchIdentity }, { "payload", payload } });
    submitLaunch();
}

void CloudAccount::submitLaunch()
{
    const auto intent = m_session.value("launchIntent").toMap();
    if (!launchAuthorized() || intent.value("owner").toMap() != m_launchIdentity || intent.contains("id"))
        return;
    const quint64 run = ++m_launchRun;
    auto request = launchRequest("servers");
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const auto body =
            QJsonDocument(QJsonObject::fromVariantMap(intent.value("payload").toMap())).toJson(QJsonDocument::Compact);
    setLaunchState("submitting", tr("Submitting your order…"));
    auto *reply = m_network->post(request, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, run, intent] {
        reply->deleteLater();
        if (run != m_launchRun || !launchAuthorized())
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        const auto id = data.value("id").toString();
        if ((status == 201 || status == 200) && validId(id)) {
            m_orderId = id;
            auto saved = intent;
            saved.insert("id", id);
            storeLaunchIntent(saved);
            setLaunchState("tracking", tr("Checking server setup…"));
            pollLaunch();
            return;
        }
        const auto code = data.value("code").toString();
        if (status == 422 && (code == "insufficient_balance" || code == "quote_changed")) {
            storeLaunchIntent({ });
            setLaunchState("error",
                           code == "insufficient_balance"
                                   ? tr("The team balance is too low for this order.")
                                   : tr("The price or availability changed. Review a new quote."));
        } else if (status == 403 && data.value("error").toObject().value("code").toString() == "email_not_verified") {
            setLaunchState("uncertain", tr("Verify your email before retrying this order."));
        } else if (status == 410 && code == "idempotency_gone") {
            storeLaunchIntent({ });
            setLaunchState("failed", tr("This order’s server is no longer available."));
        } else {
            setLaunchState("uncertain", tr("The order was not confirmed. Retry the same order to check it."));
        }
    });
}

void CloudAccount::retryLaunch()
{
    if (!launchAuthorized())
        return;
    if (m_launchPhase == "uncertain")
        submitLaunch();
    else if (m_launchPhase == "statusError")
        pollLaunch();
    else if (m_launchPhase == "error")
        loadLaunchOffers(m_billingMode);
}

void CloudAccount::pollLaunch()
{
    const auto intent = m_session.value("launchIntent").toMap();
    const auto id = intent.value("id").toString();
    if (!launchAuthorized() || !validId(id) || intent.value("owner").toMap() != m_launchIdentity)
        return;
    const quint64 run = ++m_launchRun;
    m_launchPoll.stop();
    auto *reply = m_network->get(launchRequest("servers/" + id));
    connect(reply, &QNetworkReply::finished, this, [this, reply, run, id] {
        reply->deleteLater();
        if (run != m_launchRun || !launchAuthorized())
            return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        if (code == 404 && data.value("code").toString() == "server_unavailable") {
            storeLaunchIntent({ });
            setLaunchState("failed", tr("This order’s server is no longer available."));
            return;
        }
        if (reply->error() != QNetworkReply::NoError || data.value("server").toObject().value("id").toString() != id) {
            setLaunchState("statusError", tr("Server ordered. Waiting for a status update…"));
            m_launchPoll.start(15000);
            return;
        }
        processLaunchStatus(data);
    });
}

void CloudAccount::processLaunchStatus(const QJsonObject &status)
{
    const auto phase = status.value("phase").toString();
    const auto server = status.value("server").toObject();
    if (phase == "creating" || phase == "installing") {
        setLaunchState("tracking", phase == "creating" ? tr("Creating the server…") : tr("Installing AmneziaWG…"));
        m_launchPoll.start(5000);
        return;
    }
    if (phase == "ready" && !server.value("name").toString().isEmpty() && !server.value("profile").toObject().isEmpty()) {
        const auto result = m_importer(m_origin, server.value("id").toString(), server.value("name").toString(),
                                       server.value("profile").toObject());
        if (result == cloudServerImport::Result::Added || result == cloudServerImport::Result::Existing) {
            storeLaunchIntent({ });
            m_hasSyncedServers = true;
            setLaunchState("ready",
                           tr("%1 is ready and saved in your server list.").arg(server.value("name").toString()));
            emit changed();
            return;
        }
    }
    if (phase == "failed") {
        storeLaunchIntent({ });
        setLaunchState("failed", tr("Setup failed. Open the web panel to manage this server and its charges."));
    } else {
        setLaunchState("statusError", tr("Server ordered. The connection could not be imported yet."));
        m_launchPoll.start(15000);
    }
}

void CloudAccount::finishLaunch()
{
    if (m_launchPhase == "ready" || m_launchPhase == "failed") {
        m_orderId.clear();
        m_launchOffers.clear();
        setLaunchState("idle");
    }
}
