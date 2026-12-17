import QtQuick
import QtQuick.Layouts

import "../Components"
import "../Controls2"
import "../Controls2/TextTypes"

PageType {
    id: root
    readonly property var account: typeof CloudAccountController !== "undefined" ? CloudAccountController : null
    readonly property bool authorized: !!account && account.launchAuthorized
    readonly property string phase: account ? account.launchPhase : ""
    readonly property bool hourly: !!account && account.billingMode === "pay_as_you_go"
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
        return hourly ? qsTr("%1 per hour").arg(money(Number(option.ongoing.hourly_rate_minor) / 100, option.currency, 6))
                      : qsTr("%1 per month").arg(money(Number(option.amount_required_minor) / 100, option.currency, 2))
    }

    function terms(option) {
        if (!option)
            return ""
        const ongoing = option.ongoing
        const lines = [rate(option)]
        if (hourly) {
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

                BodyTextType {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    textFormat: Text.PlainText
                    text: root.authorized ? root.account.launchMessage : ""
                }
                Repeater {
                    model: root.phase === "choose" && !root.offer ? root.account.launchOffers : []
                    delegate: ListItemType {
                        required property int index
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label
                        subtitle: root.rate(modelData)
                        trailingIconSource: "qrc:/images/controls/chevron-right.svg"
                        onClicked: root.selection = index
                    }
                }
                ListItemType {
                    Layout.fillWidth: true
                    visible: !!root.offer
                    text: root.offer ? root.offer.label : ""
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
