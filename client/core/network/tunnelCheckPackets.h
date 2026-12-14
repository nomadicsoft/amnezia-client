#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QList>

namespace TunnelCheckPackets
{
    QByteArray dnsQuestion(quint16 id, const QByteArray &hostname);
    bool truncatedDnsReply(const QByteArray &packet, quint16 id, const QByteArray &hostname);
    QList<QHostAddress> dnsAnswers(const QByteArray &packet, quint16 id, const QByteArray &hostname);
    bool completeResponse(const QByteArray &response, const QByteArray &expected);
}
