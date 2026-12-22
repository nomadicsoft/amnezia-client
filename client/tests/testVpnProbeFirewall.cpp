#include "platforms/windows/daemon/vpnProbeFirewall.h"

#include <iphlpapi.h>
#include <netioapi.h>

#include <QCoreApplication>
#include <QScopeGuard>
#include <QUuid>
#include <QtTest>

class VpnProbeFirewallTest : public QObject
{
    Q_OBJECT
private:
    HANDLE m_engine = nullptr;
    GUID m_sublayer {};
    quint32 m_interface = 0;
    quint64 m_luid = 0;
    const QHostAddress m_endpoint { "192.0.2.1" };

    void verifyRemoved(const QList<quint64> &ids)
    {
        for (const auto id : ids) {
            FWPM_FILTER0 *filter = nullptr;
            const auto result = FwpmFilterGetById0(m_engine, id, &filter);
            if (filter)
                FwpmFreeMemory0(reinterpret_cast<void **>(&filter));
            QCOMPARE(result, DWORD(FWP_E_FILTER_NOT_FOUND));
        }
    }

private slots:
    void init()
    {
        if (!QByteArray(QTest::currentTestFunction()).startsWith("native"))
            return;

        MIB_IF_TABLE2 *adapters = nullptr;
        QVERIFY(GetIfTable2(&adapters) == NO_ERROR);
        for (ULONG i = 0; i < adapters->NumEntries; ++i) {
            const auto &adapter = adapters->Table[i];
            if (adapter.OperStatus == IfOperStatusUp && adapter.InterfaceAndOperStatusFlags.HardwareInterface) {
                m_interface = adapter.InterfaceIndex;
                m_luid = adapter.InterfaceLuid.Value;
                break;
            }
        }
        FreeMibTable(adapters);
        if (!m_interface)
            QSKIP("An active physical Windows network adapter is required");

        const auto opened = FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr, nullptr, &m_engine);
        if (opened == ERROR_ACCESS_DENIED)
            QSKIP("Run the native firewall tests from an elevated terminal");
        QCOMPARE(opened, DWORD(ERROR_SUCCESS));
        m_sublayer = static_cast<GUID>(QUuid::createUuid());
        FWPM_SUBLAYER0 sublayer {};
        sublayer.subLayerKey = m_sublayer;
        wchar_t name[] = L"AtmosVPN probe test sublayer";
        sublayer.displayData.name = name;
        sublayer.weight = 1;
        const auto added = FwpmSubLayerAdd0(m_engine, &sublayer, nullptr);
        if (added == ERROR_ACCESS_DENIED)
            QSKIP("Run the native firewall tests from an elevated terminal");
        QCOMPARE(added, DWORD(ERROR_SUCCESS));
    }

    void cleanup()
    {
        if (m_engine) {
            FwpmSubLayerDeleteByKey0(m_engine, &m_sublayer);
            FwpmEngineClose0(m_engine);
            m_engine = nullptr;
        }
    }

    void strictKillSwitchRejectsPermission()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        QCOMPARE(access.open(m_endpoint, 51820, 1, m_sublayer, true), quint64(0));
        QVERIFY(access.m_leases.isEmpty());
    }

    void invalidRequestsDoNotCreateLeases()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        for (const auto &endpoint : { QHostAddress(), QHostAddress("0.0.0.0"), QHostAddress("127.0.0.1"),
                                      QHostAddress("224.0.0.1"), QHostAddress("255.255.255.255"), QHostAddress("::1") })
            QCOMPARE(access.open(endpoint, 51820, 1, m_sublayer, false), quint64(0));
        QCOMPARE(access.open(m_endpoint, 0, 1, m_sublayer, false), quint64(0));
        QCOMPARE(access.open(m_endpoint, 51820, 0, m_sublayer, false), quint64(0));
        QVERIFY(access.m_leases.isEmpty());
    }

    void nativeLeaseIsScopedAndRevoked()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        const auto token = access.open(m_endpoint, 51820, m_interface, m_sublayer, false);
        QVERIFY(token);
        const auto ids = access.m_leases.value(token).filters;
        QCOMPARE(ids.size(), 2);

        FWP_BYTE_BLOB *appId = nullptr;
        const auto executable = QCoreApplication::applicationFilePath().toStdWString();
        QCOMPARE(FwpmGetAppIdFromFileName0(executable.c_str(), &appId), DWORD(ERROR_SUCCESS));
        const auto freeAppId = qScopeGuard([&] { FwpmFreeMemory0(reinterpret_cast<void **>(&appId)); });
        int layer = 0;
        for (const auto id : ids) {
            FWPM_FILTER0 *filter = nullptr;
            QCOMPARE(FwpmFilterGetById0(m_engine, id, &filter), DWORD(ERROR_SUCCESS));
            const auto freeFilter = qScopeGuard([&] { FwpmFreeMemory0(reinterpret_cast<void **>(&filter)); });
            QVERIFY(IsEqualGUID(filter->subLayerKey, m_sublayer));
            QVERIFY(IsEqualGUID(filter->layerKey,
                                layer++ ? FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4 : FWPM_LAYER_ALE_AUTH_CONNECT_V4));
            QCOMPARE(filter->action.type, FWP_ACTION_PERMIT);
            QCOMPARE(filter->numFilterConditions, UINT32(5));
            const auto conditions = filter->filterCondition;
            for (UINT32 i = 0; i < 5; ++i)
                QCOMPARE(conditions[i].matchType, FWP_MATCH_EQUAL);
            QSet<int> matched;
            for (UINT32 i = 0; i < 5; ++i) {
                const auto &condition = conditions[i];
                const auto &value = condition.conditionValue;
                if (IsEqualGUID(condition.fieldKey, FWPM_CONDITION_ALE_APP_ID)) {
                    QCOMPARE(value.type, FWP_BYTE_BLOB_TYPE);
                    QCOMPARE(QByteArray(reinterpret_cast<char *>(value.byteBlob->data), value.byteBlob->size),
                             QByteArray(reinterpret_cast<char *>(appId->data), appId->size));
                    matched.insert(0);
                } else if (IsEqualGUID(condition.fieldKey, FWPM_CONDITION_IP_PROTOCOL)) {
                    QCOMPARE(value.type, FWP_UINT8);
                    QCOMPARE(value.uint8, UINT8(IPPROTO_UDP));
                    matched.insert(1);
                } else if (IsEqualGUID(condition.fieldKey, FWPM_CONDITION_IP_REMOTE_ADDRESS)) {
                    QCOMPARE(value.type, FWP_UINT32);
                    QCOMPARE(value.uint32, m_endpoint.toIPv4Address());
                    matched.insert(2);
                } else if (IsEqualGUID(condition.fieldKey, FWPM_CONDITION_IP_REMOTE_PORT)) {
                    QCOMPARE(value.type, FWP_UINT16);
                    QCOMPARE(value.uint16, UINT16(51820));
                    matched.insert(3);
                } else if (IsEqualGUID(condition.fieldKey, FWPM_CONDITION_IP_LOCAL_INTERFACE)) {
                    QCOMPARE(value.type, FWP_UINT64);
                    QCOMPARE(*value.uint64, m_luid);
                    matched.insert(4);
                }
            }
            QCOMPARE(matched.size(), 5);
        }
        QCOMPARE(access.open(m_endpoint, 51821, m_interface, m_sublayer, false), quint64(0));
        QVERIFY(access.close(token));
        verifyRemoved(ids);
        QVERIFY(!access.close(token));
    }

    void nativeClearInvalidatesOldLease()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        const auto first = access.open(m_endpoint, 51820, m_interface, m_sublayer, false);
        QVERIFY(first);
        const auto ids = access.m_leases.value(first).filters;
        QVERIFY(access.clear());
        verifyRemoved(ids);
        const auto second = access.open(m_endpoint, 51821, m_interface, m_sublayer, false);
        QVERIFY(second && second != first);
        QVERIFY(!access.close(first));
        QVERIFY(access.m_leases.contains(second));
        QVERIFY(access.close(second));
    }

    void nativeLeaseExpiresWithoutClientCleanup()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        const auto token = access.open(m_endpoint, 51820, m_interface, m_sublayer, false);
        QVERIFY(token);
        const auto ids = access.m_leases.value(token).filters;
        QTRY_VERIFY_WITH_TIMEOUT(access.m_leases.isEmpty(), 28000);
        verifyRemoved(ids);
    }

    void nativeFailedGrantLeavesNoLease()
    {
        VpnProbeFirewall access(QCoreApplication::applicationFilePath());
        const auto missingSublayer = static_cast<GUID>(QUuid::createUuid());
        QCOMPARE(access.open(m_endpoint, 51820, m_interface, missingSublayer, false), quint64(0));
        QVERIFY(access.m_leases.isEmpty());
        const auto token = access.open(m_endpoint, 51820, m_interface, m_sublayer, false);
        QVERIFY(token);
        QVERIFY(access.close(token));
    }
};

QTEST_GUILESS_MAIN(VpnProbeFirewallTest)
#include "testVpnProbeFirewall.moc"
