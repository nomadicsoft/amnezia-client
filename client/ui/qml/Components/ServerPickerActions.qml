import QtQuick
import QtQuick.Layouts
import Style 1.0

import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    required property var scan
    spacing: 4

    RowLayout {
        Layout.fillWidth: true

        BodyTextType {
            Layout.fillWidth: true
            text: qsTranslate("PageHome", "Servers")
            color: AmneziaStyle.color.textTertiary
        }
        ButtonType {
            objectName: "checkServersNow"
            visible: !!root.scan
            enabled: visible && !root.scan.running
            size: ButtonType.Small
            variant: ButtonType.Secondary
            text: qsTr("Check now")
            onClicked: root.scan.startBackground()
        }
    }

    OperationProgress {
        objectName: "serverCheckProgress"
        Layout.fillWidth: true
        Layout.topMargin: 6
        Layout.bottomMargin: 8
        running: !!root.scan && root.scan.running
        progress: root.scan ? root.scan.backgroundProgress : -1
        visible: text.length > 0
        text: {
            if (!root.scan)
                return ""
            if (!root.scan.automaticChecks && !root.scan.running && !root.scan.blocked)
                return qsTr("Automatic checks are off.")
            return root.scan.status
        }
    }
}
