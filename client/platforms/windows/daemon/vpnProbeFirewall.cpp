#include "vpnProbeFirewall.h"

#include <iphlpapi.h>
#include <netioapi.h>

#include <QFileInfo>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTimer>
#include <utility>

VpnProbeFirewall::VpnProbeFirewall(QString executable, QObject *parent)
    : QObject(parent), m_executable(std::move(executable))
{
}

VpnProbeFirewall::~VpnProbeFirewall()
{
    clear();
}

quint64 VpnProbeFirewall::open(const QHostAddress &endpoint, quint16 port, quint32 interfaceIndex, const GUID &sublayer,
                               bool strictKillSwitch)
{
    if (strictKillSwitch || !m_leases.isEmpty() || !port || !interfaceIndex
        || endpoint.protocol() != QAbstractSocket::IPv4Protocol || endpoint.isLoopback() || endpoint.isMulticast()
        || endpoint == QHostAddress::AnyIPv4 || endpoint == QHostAddress::Broadcast || !QFileInfo(m_executable).isFile())
        return 0;

    MIB_IF_ROW2 adapter {};
    adapter.InterfaceIndex = interfaceIndex;
    if (GetIfEntry2(&adapter) != NO_ERROR || adapter.OperStatus != IfOperStatusUp
        || !adapter.InterfaceAndOperStatusFlags.HardwareInterface)
        return 0;

    FWP_BYTE_BLOB *appId = nullptr;
    const auto executable = m_executable.toStdWString();
    if (FwpmGetAppIdFromFileName0(executable.c_str(), &appId) != ERROR_SUCCESS)
        return 0;
    const auto freeAppId = qScopeGuard([&] { FwpmFreeMemory0(reinterpret_cast<void **>(&appId)); });

    FWPM_SESSION0 session {};
    session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    session.txnWaitTimeoutInMSec = 1000;
    HANDLE engine = nullptr;
    if (FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr, &session, &engine) != ERROR_SUCCESS)
        return 0;
    auto closeEngine = qScopeGuard([&] { FwpmEngineClose0(engine); });
    if (FwpmTransactionBegin0(engine, 0) != ERROR_SUCCESS)
        return 0;

    FWPM_FILTER_CONDITION0 conditions[5] {};
    for (auto &condition : conditions)
        condition.matchType = FWP_MATCH_EQUAL;
    conditions[0].fieldKey = FWPM_CONDITION_ALE_APP_ID;
    conditions[0].conditionValue.type = FWP_BYTE_BLOB_TYPE;
    conditions[0].conditionValue.byteBlob = appId;
    conditions[1].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    conditions[1].conditionValue.type = FWP_UINT8;
    conditions[1].conditionValue.uint8 = IPPROTO_UDP;
    conditions[2].fieldKey = FWPM_CONDITION_IP_REMOTE_ADDRESS;
    conditions[2].conditionValue.type = FWP_UINT32;
    conditions[2].conditionValue.uint32 = endpoint.toIPv4Address();
    conditions[3].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    conditions[3].conditionValue.type = FWP_UINT16;
    conditions[3].conditionValue.uint16 = port;
    conditions[4].fieldKey = FWPM_CONDITION_IP_LOCAL_INTERFACE;
    conditions[4].conditionValue.type = FWP_UINT64;
    conditions[4].conditionValue.uint64 = &adapter.InterfaceLuid.Value;

    FWPM_FILTER0 filter {};
    auto name = QStringLiteral("AtmosVPN temporary encrypted server check").toStdWString();
    filter.displayData.name = name.data();
    filter.subLayerKey = sublayer;
    filter.action.type = FWP_ACTION_PERMIT;
    filter.flags = FWPM_FILTER_FLAG_CLEAR_ACTION_RIGHT;
    filter.weight.type = FWP_UINT8;
    filter.weight.uint8 = 15;
    filter.numFilterConditions = 5;
    filter.filterCondition = conditions;

    Lease lease { engine, {} };
    for (const auto &layer : { FWPM_LAYER_ALE_AUTH_CONNECT_V4, FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4 }) {
        filter.layerKey = layer;
        filter.filterKey = {};
        UINT64 id = 0;
        if (FwpmFilterAdd0(engine, &filter, nullptr, &id) != ERROR_SUCCESS)
            return 0;
        lease.filters.append(id);
    }
    if (FwpmTransactionCommit0(engine) != ERROR_SUCCESS)
        return 0;

    quint64 token = 0;
    while (!token)
        token = QRandomGenerator::system()->generate64();
    m_leases.insert(token, lease);
    closeEngine.dismiss();
    QTimer::singleShot(25000, this, [this, token] { close(token); });
    return token;
}

bool VpnProbeFirewall::close(quint64 token)
{
    const auto lease = m_leases.constFind(token);
    if (lease == m_leases.cend())
        return false;
    if (FwpmEngineClose0(lease->engine) != ERROR_SUCCESS) {
        QTimer::singleShot(1000, this, [this, token] { close(token); });
        return false;
    }
    m_leases.remove(token);
    return true;
}

bool VpnProbeFirewall::clear()
{
    bool cleared = true;
    for (const auto token : m_leases.keys())
        cleared = close(token) && cleared;
    return cleared;
}
