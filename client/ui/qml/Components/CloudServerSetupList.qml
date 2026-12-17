import QtQuick
import QtQuick.Layouts

import "CloudLocation.js" as CloudLocation
import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root

    required property var account
    property bool expanded: false
    property bool showRefresh: false
    readonly property var servers: account && account.signedIn ? account.serversNeedingSetup : []

    spacing: 4

    ListItemType {
        Layout.fillWidth: true
        text: qsTr("Needs setup (%1)").arg(root.servers.length)
        trailingIconSource: root.expanded ? "qrc:/images/controls/chevron-up.svg" : "qrc:/images/controls/chevron-down.svg"
        onClicked: root.expanded = !root.expanded
    }

    BodyTextType {
        Layout.fillWidth: true
        visible: root.expanded
        text: qsTr("There is no usable cloud profile for these servers. Open a server’s setup page, then refresh once its connection key is ready.")
    }

    Repeater {
        model: root.expanded ? root.servers : []
        delegate: ListItemType {
            required property var modelData
            Layout.fillWidth: true
            flagCode: CloudLocation.flag(modelData)
            subtitle: CloudLocation.description(modelData)
            text: modelData.name
            trailingIconSource: "qrc:/images/controls/external-link.svg"
            Accessible.description: qsTr("Open server setup in browser")
            onClicked: Qt.openUrlExternally(modelData.setupUrl)
        }
    }

    ButtonType {
        Layout.fillWidth: true
        visible: root.expanded && root.showRefresh
        enabled: !!root.account && !root.account.pulling
        variant: ButtonType.Secondary
        text: qsTranslate("CloudAccountSettings", "Refresh")
        onClicked: root.account.refreshServers()
    }
    BodyTextType {
        Layout.fillWidth: true
        visible: root.expanded && root.showRefresh && text.length > 0
        textFormat: Text.PlainText
        text: root.account ? root.account.pullMessage : ""
    }
}
