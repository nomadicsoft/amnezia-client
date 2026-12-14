#include "tunnelCheckPackets.h"

#include <QtEndian>

namespace
{
    quint16 word(const QByteArray &data, qsizetype offset)
    {
        return qFromBigEndian<quint16>(data.constData() + offset);
    }

    bool skipName(const QByteArray &data, qsizetype &offset)
    {
        while (offset < data.size()) {
            const auto length = quint8(data.at(offset++));
            if (length == 0)
                return true;
            if ((length & 0xc0) == 0xc0) {
                if (offset >= data.size())
                    return false;
                const auto target = ((length & 0x3f) << 8) | quint8(data.at(offset++));
                return target < offset - 2;
            }
            if (length > 63 || length > data.size() - offset)
                return false;
            offset += length;
        }
        return false;
    }
}

QByteArray TunnelCheckPackets::dnsQuestion(quint16 id, const QByteArray &hostname)
{
    QByteArray packet(12, '\0');
    qToBigEndian(id, packet.data());
    packet[2] = 1;
    packet[5] = 1;
    for (const auto &label : hostname.split('.')) {
        packet.append(char(label.size()));
        packet.append(label);
    }
    packet.append("\0\0\1\0\1", 5);
    return packet;
}

namespace
{
    qsizetype answerOffset(const QByteArray &packet, quint16 id, const QByteArray &hostname, quint16 flags)
    {
        const auto question = TunnelCheckPackets::dnsQuestion(id, hostname).mid(12);
        if (packet.size() < 12 + question.size() || word(packet, 0) != id || (word(packet, 2) & 0xfa0f) != flags
            || word(packet, 4) != 1 || packet.mid(12, question.size()).toLower() != question.toLower())
            return 0;
        return 12 + question.size();
    }
}

bool TunnelCheckPackets::truncatedDnsReply(const QByteArray &packet, quint16 id, const QByteArray &hostname)
{
    return answerOffset(packet, id, hostname, 0x8200) != 0;
}

QList<QHostAddress> TunnelCheckPackets::dnsAnswers(const QByteArray &packet, quint16 id, const QByteArray &hostname)
{
    auto offset = answerOffset(packet, id, hostname, 0x8000);
    if (!offset)
        return { };
    QList<QHostAddress> addresses;
    const auto count = word(packet, 6);
    for (int i = 0; i < count; ++i) {
        if (!skipName(packet, offset) || packet.size() - offset < 10)
            return { };
        const auto length = word(packet, offset + 8);
        if (length > packet.size() - offset - 10)
            return { };
        if (word(packet, offset) == 1 && word(packet, offset + 2) == 1 && length == 4)
            addresses.append(QHostAddress(qFromBigEndian<quint32>(packet.constData() + offset + 10)));
        offset += 10 + length;
    }
    return addresses;
}

bool TunnelCheckPackets::completeResponse(const QByteArray &response, const QByteArray &expected)
{
    const auto separator = response.indexOf("\r\n\r\n");
    if (separator < 0 || response.mid(separator + 4) != expected)
        return false;
    const auto headers = response.left(separator).split('\n');
    const auto status = headers.first().trimmed().split(' ');
    if (status.size() < 2 || (status[0] != "HTTP/1.0" && status[0] != "HTTP/1.1") || status[1] != "200")
        return false;
    for (const auto &header : headers.sliced(1)) {
        const auto colon = header.indexOf(':');
        if (colon < 1)
            return false;
        const auto name = header.left(colon).trimmed().toLower();
        const auto value = header.mid(colon + 1).trimmed();
        if (name == "transfer-encoding" || (name == "content-encoding" && value.toLower() != "identity"))
            return false;
        if (name == "content-length" && value != QByteArray::number(expected.size()))
            return false;
    }
    return true;
}
