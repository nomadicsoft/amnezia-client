import QtQuick
import QtQuick.Layouts

import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    required property var scan
    spacing: 8

    SwitchRowType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        text: qsTr("Check automatically every 15 minutes")
        checked: !!root.scan && root.scan.automaticChecks
        onToggled: root.scan.automaticChecks = checked
    }

    ButtonType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        variant: root.scan && root.scan.running ? ButtonType.Secondary : ButtonType.Primary
        text: root.scan && root.scan.running ? qsTr("Cancel server checks") : qsTr("Check in background")
        onClicked: {
            if (root.scan.running)
                root.scan.cancel()
            else
                root.scan.startBackground()
        }
    }

    ButtonType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        visible: !!root.scan && !root.scan.running
        variant: ButtonType.Secondary
        text: qsTr("Check by switching connections")
        onClicked: root.scan.start()
    }

    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        visible: text.length > 0
        text: root.scan ? root.scan.status : ""
    }
}
