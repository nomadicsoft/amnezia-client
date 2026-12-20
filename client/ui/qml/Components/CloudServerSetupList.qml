import QtQuick
import QtQuick.Layouts

import "CloudLocation.js" as CloudLocation
import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root

    required property var account
    property bool expanded: false
    readonly property bool canOpenSetup: !!account && account.serverCreationEnabled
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
        text: (root.canOpenSetup
               ? qsTr("These servers came from your %1 team. Open a server to check its setup, then refresh the list when its connection key is ready.")
               : qsTr("These servers came from your %1 team. Refresh the list when their connection keys are ready."))
              .arg(root.account ? root.account.serviceName : "")
        wrapMode: Text.Wrap
    }

    Repeater {
        model: root.expanded ? root.servers : []
        delegate: ListItemType {
            required property var modelData
            Layout.fillWidth: true
            flagCode: CloudLocation.flag(modelData)
            readonly property string reason: modelData.profileMissing ? qsTr("No connection profile available")
                                                                      : qsTr("Could not import the connection profile")
            subtitle: [CloudLocation.description(modelData), reason].filter(Boolean).join("\n")
            text: modelData.name
            enabled: root.canOpenSetup
            trailingIconSource: root.canOpenSetup ? "qrc:/images/controls/external-link.svg" : ""
            Accessible.description: root.canOpenSetup ? qsTr("Open server setup in browser") : reason
            onClicked: if (root.canOpenSetup) Qt.openUrlExternally(modelData.setupUrl)
        }
    }
}
