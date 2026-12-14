#include <winsock2.h>
#include <ws2tcpip.h>

#include <iphlpapi.h>

#include "tunnelNetwork.h"

#include <QNetworkProxy>
#include <algorithm>
#include <limits>
#include <vector>

namespace
{
    using Buffer = std::vector<unsigned char>;

    Buffer adapters(ULONG family = AF_INET)
    {
        ULONG size = 15000;
        for (int retry = 0; retry < 3; ++retry) {
            Buffer buffer(size);
            auto *list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
            const auto result = GetAdaptersAddresses(family, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, list, &size);
            if (result == NO_ERROR)
                return buffer;
            if (result != ERROR_BUFFER_OVERFLOW)
                break;
        }
        return { };
    }

    QHostAddress ipv4(const SOCKET_ADDRESS &address)
    {
        if (!address.lpSockaddr || address.lpSockaddr->sa_family != AF_INET)
            return { };
        const auto *v4 = reinterpret_cast<const sockaddr_in *>(address.lpSockaddr);
        return QHostAddress(ntohl(v4->sin_addr.s_addr));
    }

    bool hardware(const IP_ADAPTER_ADDRESSES &adapter, bool &isHardware)
    {
        MIB_IF_ROW2 row { };
        row.InterfaceLuid = adapter.Luid;
        if (GetIfEntry2(&row) != NO_ERROR)
            return false;
        isHardware = row.InterfaceAndOperStatusFlags.HardwareInterface;
        return true;
    }
}

TunnelNetwork::Interface TunnelNetwork::find(const QString &adapterName, const QString &localAddress,
                                             const QStringList &configuredDns)
{
    const QHostAddress source(localAddress.section('/', 0, 0));
    if (adapterName.isEmpty() || (!localAddress.isEmpty() && source.protocol() != QAbstractSocket::IPv4Protocol))
        return { };
    Interface match;
    const auto buffer = adapters();
    for (auto *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp
            || adapterName.compare(QString::fromWCharArray(a->FriendlyName), Qt::CaseInsensitive) != 0)
            continue;
        for (auto *u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto address = ipv4(u->Address);
            if (address.isNull() || address.isLoopback() || address == QHostAddress::AnyIPv4
                || (!source.isNull() && address != source) || u->DadState != IpDadStatePreferred)
                continue;
            bool isHardware;
            if (match.index || !hardware(*a, isHardware) || isHardware || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
                return { };
            match.index = a->IfIndex;
            match.luid = a->Luid.Value;
            match.source = address;
            for (auto *dns = a->FirstDnsServerAddress; dns; dns = dns->Next) {
                const auto address = ipv4(dns->Address);
                if (!address.isNull() && !match.resolvers.contains(address))
                    match.resolvers.append(address);
            }
        }
    }
    if (match.index && match.resolvers.isEmpty()) {
        for (const auto &value : configuredDns) {
            const QHostAddress address(value);
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !match.resolvers.contains(address))
                match.resolvers.append(address);
        }
    }
    return match;
}

bool TunnelNetwork::Interface::routes(const QHostAddress &destination) const
{
    if (!index || destination.protocol() != QAbstractSocket::IPv4Protocol || destination.isLoopback())
        return false;
    SOCKADDR_INET remote { };
    remote.Ipv4.sin_family = AF_INET;
    remote.Ipv4.sin_addr.s_addr = htonl(destination.toIPv4Address());
    MIB_IPFORWARD_ROW2 route { };
    SOCKADDR_INET bestSource { };
    return GetBestRoute2(nullptr, 0, nullptr, &remote, 0, &route, &bestSource) == NO_ERROR
            && route.InterfaceLuid.Value == luid && route.InterfaceIndex == index;
}

bool TunnelNetwork::Interface::bind(QAbstractSocket &socket) const
{
    socket.setProxy(QNetworkProxy::NoProxy);
    if (!socket.bind(source, 0))
        return false;
    const DWORD networkOrderIndex = htonl(index);
    return setsockopt(static_cast<SOCKET>(socket.socketDescriptor()), IPPROTO_IP, IP_UNICAST_IF,
                      reinterpret_cast<const char *>(&networkOrderIndex), sizeof(networkOrderIndex))
            == 0;
}

bool TunnelNetwork::Interface::isBound(const QAbstractSocket &socket) const
{
    DWORD selected = 0;
    int length = sizeof(selected);
    return socket.localAddress() == source
            && getsockopt(static_cast<SOCKET>(socket.socketDescriptor()), IPPROTO_IP, IP_UNICAST_IF,
                          reinterpret_cast<char *>(&selected), &length)
            == 0
            && ntohl(selected) == index;
}

quint32 TunnelNetwork::physicalInterface(const QHostAddress &endpoint)
{
    if (endpoint.protocol() != QAbstractSocket::IPv4Protocol || endpoint.isLoopback() || endpoint.isMulticast()
        || endpoint == QHostAddress::AnyIPv4 || endpoint == QHostAddress::Broadcast)
        return 0;
    SOCKADDR_INET remote { };
    remote.Ipv4.sin_family = AF_INET;
    remote.Ipv4.sin_addr.s_addr = htonl(endpoint.toIPv4Address());
    quint32 index = 0;
    int prefix = -1;
    quint64 metric = std::numeric_limits<quint64>::max();
    const auto buffer = adapters();
    for (auto *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next) {
        bool isHardware;
        if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress || !hardware(*a, isHardware) || !isHardware)
            continue;
        MIB_IPFORWARD_ROW2 route { };
        SOCKADDR_INET source { };
        if (GetBestRoute2(nullptr, a->IfIndex, nullptr, &remote, 0, &route, &source) != NO_ERROR
            || route.InterfaceIndex != a->IfIndex || source.si_family != AF_INET || !source.Ipv4.sin_addr.s_addr)
            continue;
        const int length = route.DestinationPrefix.PrefixLength;
        const quint64 cost = quint64(route.Metric) + a->Ipv4Metric;
        if (length > prefix || (length == prefix && cost < metric)) {
            index = a->IfIndex;
            prefix = length;
            metric = cost;
        } else if (length == prefix && cost == metric) {
            index = 0;
        }
    }
    return index;
}

QByteArray TunnelNetwork::physicalNetwork()
{
    QList<QByteArray> links;
    const auto buffer = adapters(AF_UNSPEC);
    for (auto *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next) {
        bool isHardware;
        if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress || !hardware(*a, isHardware) || !isHardware)
            continue;
        QList<QByteArray> parts { QByteArray::number(a->Luid.Value), QByteArray::number(a->Ipv4Metric),
                                  QByteArray(reinterpret_cast<const char *>(&a->NetworkGuid), sizeof(GUID)).toHex() };
        for (auto *g = a->FirstGatewayAddress; g; g = g->Next)
            parts.append(QHostAddress(g->Address.lpSockaddr).toString().toLatin1());
        for (auto *u = a->FirstUnicastAddress; u; u = u->Next)
            if (u->SuffixOrigin != IpSuffixOriginRandom)
                parts.append(QHostAddress(u->Address.lpSockaddr).toString().toLatin1());
        std::sort(parts.begin(), parts.end());
        links.append(parts.join(','));
    }
    std::sort(links.begin(), links.end());
    return links.join('|');
}
