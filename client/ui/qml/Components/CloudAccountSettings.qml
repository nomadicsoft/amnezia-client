import QtQuick
import QtQuick.Layouts
import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    property var account
    property bool expanded: false
    spacing: 0

    ListItemType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        text: qsTr("Cloud account")
        subtitle: root.account ? root.account.message : ""
        icon.source: "qrc:/images/controls/globe-2.svg"
        trailingIconSource: root.expanded ? "qrc:/images/controls/chevron-up.svg" : "qrc:/images/controls/chevron-down.svg"
        onClicked: root.expanded = !root.expanded
    }

    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: 32
        Layout.rightMargin: 32
        visible: !!root.account && root.account.signedIn
        textFormat: Text.PlainText
        text: visible ? qsTr("Signed in as %1").arg(root.account.userName) : ""
    }
    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: 32
        Layout.rightMargin: 32
        visible: !!root.account && root.account.signedIn
        textFormat: Text.PlainText
        text: visible ? qsTr("Team · %1").arg(root.account.teamName) : ""
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 32
        Layout.rightMargin: 32
        visible: root.expanded && !!root.account
        spacing: 4

        ButtonType {
            Layout.fillWidth: true
            visible: !!root.account && !root.account.hasSession && !root.account.busy
            text: qsTr("Sign in to CloudCompute")
            onClicked: root.account.signIn("cloudcompute")
        }
        ButtonType {
            Layout.fillWidth: true
            variant: ButtonType.Secondary
            visible: !!root.account && !root.account.hasSession && !root.account.busy
            text: qsTr("Sign in to AtmosCompute")
            onClicked: root.account.signIn("atmoscompute")
        }
        ButtonType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.signedIn
            enabled: visible && !root.account.pulling
            text: qsTr("Refresh")
            onClicked: root.account.refreshServers()
        }
        BodyTextType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.signedIn && text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            text: root.account ? root.account.pullMessage : ""
        }
        ListItemType {
            Layout.fillWidth: true
            visible: !!root.account && root.account.signedIn
            text: qsTr("Launch in web")
            icon.source: "qrc:/images/controls/globe-2.svg"
            onClicked: Qt.openUrlExternally(root.account.launchUrl)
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
    }
}
