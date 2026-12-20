import QtQuick
import QtQuick.Layouts

import "../Components"
import "../Components/CloudLocation.js" as CloudLocation
import "../Controls2"
import "../Controls2/TextTypes"

PageType {
    id: root
    readonly property var account: typeof CloudAccountController !== "undefined" && CloudAccountController.serverCreationEnabled
                                   ? CloudAccountController : null
    readonly property bool authorized: !!account && account.launchAuthorized
    readonly property string phase: account ? account.launchPhase : ""
    readonly property bool hourly: !!account && account.billingMode === "pay_as_you_go"
    readonly property int hoursPerMonth: 730
    readonly property bool waiting: authorized && ["loading", "submitting", "tracking"].includes(phase)
    property int selection: -1
    readonly property var offer: phase === "choose" && selection >= 0 && selection < account.launchOffers.length
                                 ? account.launchOffers[selection] : null

    function openOffers() {
        if (authorized && phase === "idle")
            account.loadLaunchOffers(account.billingMode)
    }

    function money(value, currency, digits) {
        return Number(value).toLocaleString(Qt.locale(), "f", digits) + " " + currency
    }

    function rate(option) {
        if (!hourly)
            return qsTr("%1 per month").arg(money(Number(option.amount_required_minor) / 100, option.currency, 2))
        const hourlyRate = Number(option.ongoing.hourly_rate_minor) / 100
        const decimalPlaces = (hourlyRate.toFixed(12).split(".")[1] || "").replace(/0+$/, "").length
        return qsTr("%1 per hour (≈%2 per month)")
            .arg(money(hourlyRate, option.currency, Math.max(2, decimalPlaces)))
            .arg(money(hourlyRate * hoursPerMonth, option.currency, 2))
    }

    function terms(option) {
        if (!option)
            return ""
        const ongoing = option.ongoing
        const lines = [rate(option)]
        if (option.vcpu && option.ram_mb && option.disk_gb)
            lines.push(qsTr("%1 vCPU · %2 GiB RAM · %3 GB disk").arg(option.vcpu)
                       .arg(Number(option.ram_mb / 1024).toLocaleString(Qt.locale(), "g", 4)).arg(option.disk_gb))
        if (option.vendor)
            lines.push([option.vendor, option.vendor_plan].filter(Boolean).join(" · "))
        if (hourly) {
            lines.push(qsTr("Monthly estimate assumes %1 hours of use and excludes extra traffic charges.").arg(hoursPerMonth))
            lines.push(qsTr("Balance hold: %1").arg(money(Number(option.amount_required_minor) / 100, option.currency, 2)))
            lines.push(qsTr("Minimum charge: %1. Minimum duration: %2 seconds. Billing unit: %3 seconds.")
                       .arg(money(Number(ongoing.minimum_charge_minor) / 100, option.currency, 6))
                       .arg(ongoing.minimum_seconds).arg(ongoing.billing_unit_seconds))
            lines.push(qsTr("Allocated resources can still be billed while stopped."))
        } else {
            lines.push(qsTr("One month is charged now and renews from the team balance, including while stopped."))
        }
        if (ongoing.transfer)
            lines.push(qsTr("Outbound traffic: %1 per GB from the first GB.")
                       .arg(money(ongoing.transfer.outbound_per_gb, option.currency, 6)))
        return lines.join("\n")
    }

    onAuthorizedChanged: Qt.callLater(openOffers)
    onPhaseChanged: if (phase !== "choose") selection = -1
    Component.onCompleted: openOffers()

    FlickableType {
        anchors.fill: parent
        contentHeight: content.implicitHeight

        ColumnLayout {
            id: content
            width: parent.width
            spacing: 0

            NavigationBarType {
                Layout.fillWidth: true
                title: qsTr("Add server")
            }

            CloudAccountSettings {
                Layout.fillWidth: true
                visible: !!root.account && !root.account.signedIn
                account: root.account
                onboarding: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 24
                spacing: 10

                BodyTextType {
                    Layout.fillWidth: true
                    visible: !!root.account && root.account.signedIn
                    textFormat: Text.PlainText
                    text: visible ? qsTranslate("CloudAccountSettings", "Team · %1").arg(root.account.teamName) : ""
                }
                BodyTextType {
                    Layout.fillWidth: true
                    visible: !!root.account && root.account.signedIn && !root.authorized
                    textFormat: Text.PlainText
                    text: qsTr("Server creation is unavailable for this session. Sign in again or open the web dashboard.")
                }
                ButtonType {
                    Layout.fillWidth: true
                    visible: !!root.account && root.account.signedIn && !root.authorized
                    variant: ButtonType.Secondary
                    text: qsTranslate("CloudAccountSettings", "Sign out")
                    onClicked: root.account.signOut()
                }

                SegmentedControlType {
                    Layout.fillWidth: true
                    visible: root.authorized && ["loading", "choose", "error"].includes(root.phase)
                    model: [qsTr("Monthly"), qsTr("Hourly")]
                    currentIndex: root.hourly ? 1 : 0
                    onActivated: function(index) {
                        root.selection = -1
                        root.account.loadLaunchOffers(index === 1 ? "pay_as_you_go" : "prepaid_monthly")
                    }
                }

                OperationProgress {
                    objectName: "launchProgress"
                    Layout.fillWidth: true
                    Layout.topMargin: root.waiting ? 32 : 8
                    Layout.bottomMargin: root.waiting ? 32 : 8
                    visible: text.length > 0
                    running: root.waiting
                    text: root.authorized ? root.account.launchMessage : ""
                }
                Repeater {
                    model: root.phase === "choose" && !root.offer ? root.account.launchOffers : []
                    delegate: ListItemType {
                        required property int index
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label
                        flagCode: CloudLocation.flag(modelData)
                        subtitle: [root.rate(modelData), modelData.vendor].filter(Boolean).join(" · ")
                        trailingIconSource: "qrc:/images/controls/chevron-right.svg"
                        onClicked: root.selection = index
                    }
                }
                ListItemType {
                    Layout.fillWidth: true
                    visible: !!root.offer
                    text: root.offer ? root.offer.label : ""
                    flagCode: CloudLocation.flag(root.offer)
                    subtitle: qsTr("Change location")
                    trailingIconSource: "qrc:/images/controls/chevron-down.svg"
                    onClicked: root.selection = -1
                }
                BodyTextType {
                    Layout.fillWidth: true
                    visible: !!root.offer
                    textFormat: Text.PlainText
                    text: root.terms(root.offer)
                }
                ButtonType {
                    objectName: "confirmPaidLaunch"
                    Layout.fillWidth: true
                    visible: !!root.offer
                    enabled: !!root.offer && root.offer.affordable
                    text: enabled ? qsTr("Confirm purchase") : qsTr("Insufficient team balance")
                    onClicked: root.account.createServer(root.selection)
                }
                ButtonType {
                    Layout.fillWidth: true
                    visible: root.authorized && ["uncertain", "statusError", "error"].includes(root.phase)
                    text: root.phase === "uncertain" ? qsTr("Retry same order") : qsTranslate("CloudAccountSettings", "Retry")
                    onClicked: root.account.retryLaunch()
                }
                ButtonType {
                    Layout.fillWidth: true
                    visible: root.phase === "ready"
                    text: qsTranslate("CloudAccountSettings", "View servers")
                    onClicked: {
                        root.account.finishLaunch()
                        PageController.goToServerList()
                    }
                }
                ButtonType {
                    Layout.fillWidth: true
                    visible: ["ready", "failed"].includes(root.phase) || (root.phase === "choose" && (root.account.launchOffers.length === 0 || (!!root.offer && !root.offer.affordable)))
                    text: root.phase === "choose" ? qsTranslate("CloudAccountSettings", "Refresh") : qsTr("Add another server")
                    onClicked: {
                        root.account.finishLaunch()
                        root.account.loadLaunchOffers(root.account.billingMode)
                    }
                }
                ButtonType {
                    Layout.fillWidth: true
                    visible: !!root.account && root.account.signedIn
                    variant: ButtonType.Text
                    text: qsTranslate("CloudAccountSettings", "Open in browser")
                    onClicked: Qt.openUrlExternally(root.account.orderUrl)
                }
            }
        }
    }
}
