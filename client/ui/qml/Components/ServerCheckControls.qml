import QtQuick
import QtQuick.Layouts

import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    required property var scan
    spacing: 8

    ButtonType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        variant: ButtonType.Secondary
        text: root.scan && root.scan.running ? qsTr("Cancel server checks") : qsTr("Check servers")
        onClicked: {
            if (root.scan.running)
                root.scan.cancel()
            else
                root.scan.start()
        }
    }

    BodyTextType {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        visible: text.length > 0
        text: root.scan ? root.scan.status : ""
    }
}
