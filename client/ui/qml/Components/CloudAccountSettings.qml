import QtQuick
import QtQuick.Layouts
import "../Config"
import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    property var account
    property bool expanded: false
    property bool onboarding: false
    readonly property int inset: onboarding ? 16 : 32
    readonly property bool canOpenServerPage: !!account && account.serverCreationEnabled && account.signedIn
    spacing: 0

    ListItemType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        visible: !root.onboarding
        text: qsTr("Cloud account")
        subtitle: root.account ? root.account.message : ""
        icon.source: "qrc:/images/controls/globe-2.svg"
        trailingIconSource: root.expanded ? "qrc:/images/controls/chevron-up.svg" : "qrc:/images/controls/chevron-down.svg"
        onClicked: root.expanded = !root.expanded
    }

    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: root.inset
        Layout.rightMargin: root.inset
        Layout.bottomMargin: 8
        visible: root.onboarding && text.length > 0
        textFormat: Text.PlainText
        text: root.account ? root.account.message : ""
    }

    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: root.inset
        Layout.rightMargin: root.inset
        visible: !!root.account && root.account.signedIn
        textFormat: Text.PlainText
        text: visible ? qsTr("Signed in as %1").arg(root.account.userName) : ""
    }
    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: root.inset
        Layout.rightMargin: root.inset
        visible: !!root.account && root.account.signedIn
        textFormat: Text.PlainText
        text: visible ? qsTr("Team · %1").arg(root.account.teamName) : ""
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: root.inset
        Layout.rightMargin: root.inset
        visible: (root.onboarding || root.expanded) && !!root.account
        spacing: 4

        ButtonType {
            Layout.fillWidth: true
            visible: !!root.account && !root.account.hasSession && !root.account.busy
            leftImageSource: root.onboarding ? "qrc:/atmos/mark.svg" : ""
            text: qsTr("Sign in to %1").arg(root.account ? root.account.serviceName : "")
            onClicked: root.account.signIn()
        }
        ListItemType {
            Layout.fillWidth: true
            visible: root.canOpenServerPage
            text: qsTr("Open in browser")
            icon.source: "qrc:/images/controls/globe-2.svg"
            onClicked: Qt.openUrlExternally(root.account.launchUrl)
        }
        ListItemType {
            readonly property string inviteUrl: "https://app.atmoscompute.com/affiliate?vpn=1"
            Layout.fillWidth: true
            visible: !root.onboarding && GC.isAtmosVpn && root.canOpenServerPage && root.account.serviceName === "AtmosCompute"
            text: qsTr("Invite a friend")
            subtitle: qsTr("Earn credit when friends use AtmosCompute.")
            icon.source: "qrc:/images/controls/share-2.svg"
            trailingIconSource: "qrc:/images/controls/external-link.svg"
            onClicked: {
                if (!Qt.openUrlExternally(inviteUrl)) {
                    PageController.showNotificationMessage(qsTr("Open %1 in your browser to invite a friend.").arg(inviteUrl))
                }
            }
        }
        ButtonType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.canCancel
            text: qsTr("Cancel")
            onClicked: root.account.cancel()
        }
        ButtonType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.hasSession && !root.account.signedIn && !root.account.busy
            text: qsTr("Retry")
            onClicked: root.account.retry()
        }
        ButtonType {
            Layout.fillWidth: true
            variant: ButtonType.Secondary
            visible: !!root.account && root.account.hasSession && !root.account.busy
            text: qsTr("Sign out")
            onClicked: root.account.signOut()
        }

        ButtonType {
            id: viewServers
            Layout.fillWidth: true
            visible: root.onboarding && !!root.account && root.account.signedIn && ServersUiController.defaultServerId !== ""
            text: qsTr("View servers")
            onClicked: PageController.goToServerList()
        }
        ButtonType {
            Layout.fillWidth: true
            visible: root.onboarding && !!root.account && root.account.signedIn && !viewServers.visible
            enabled: visible && !root.account.pulling
            text: qsTr("Refresh")
            onClicked: root.account.refreshServers()
        }
        BodyTextType {
            Layout.fillWidth: true
            visible: root.onboarding && !!root.account && root.account.signedIn && text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            text: root.account ? root.account.pullMessage : ""
        }
        CloudServerSetupList {
            Layout.fillWidth: true
            account: root.account
            visible: root.onboarding && !!root.account && root.account.signedIn && !viewServers.visible && root.account.serversNeedingSetup.length > 0
            expanded: true
        }
        ListItemType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.signedIn && !viewServers.visible
            destructive: true
            text: qsTr("Delete account")
            subtitle: qsTr("Opens your %1 profile. If you confirm deletion, you’ll lose your servers and remaining balance.")
                      .arg(root.account ? root.account.serviceName : "")
            trailingIconSource: "qrc:/images/controls/external-link.svg"
            onClicked: {
                if (!Qt.openUrlExternally(root.account.profileUrl)) {
                    PageController.showNotificationMessage(qsTr("Open %1 in your browser and choose Delete account.").arg(root.account.profileUrl))
                }
            }
        }
    }
}
