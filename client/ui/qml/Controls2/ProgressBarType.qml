import QtQuick
import QtQuick.Controls

import Style 1.0

ProgressBar {
    id: root

    implicitHeight: 4

    background: Rectangle {
        implicitHeight: 4

        radius: 2
        color: AmneziaStyle.color.bgPanel
    }

    contentItem: Item {
        implicitHeight: 4
        clip: true

        Rectangle {
            id: fill
            property real offset: 0
            x: root.indeterminate ? offset * (parent.width + width) - width : 0
            width: (root.indeterminate ? 0.32 : root.visualPosition) * parent.width
            height: parent.height

            radius: 2
            color: AmneziaStyle.color.accentLight

            NumberAnimation on offset {
                from: 0
                to: 1
                duration: 1200
                loops: Animation.Infinite
                running: root.indeterminate && root.visible
            }
        }
    }
}
