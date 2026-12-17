import QtQuick
import QtQuick.Layouts
import Style 1.0
import "../Controls2"
import "../Controls2/TextTypes"

ColumnLayout {
    id: root
    required property string text
    required property bool running
    property real progress: -1
    spacing: 10

    SpinnerType {
        Layout.alignment: Qt.AlignHCenter
        size: SpinnerType.Regular
        visible: root.running
        running: visible
        color: AmneziaStyle.color.accentLight
    }

    BodyTextType {
        Layout.fillWidth: true
        text: root.text
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }

    ProgressBarType {
        Layout.fillWidth: true
        Layout.maximumWidth: 320
        Layout.alignment: Qt.AlignHCenter
        visible: root.running
        indeterminate: root.progress < 0
        value: Math.max(0, root.progress)
        Accessible.name: root.text
    }
}
