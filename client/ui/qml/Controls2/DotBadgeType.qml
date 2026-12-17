import QtQuick

import Style 1.0

Item {
    id: root

    property color color: AmneziaStyle.color.promoRecommendation
    property real diameter: 5

    implicitWidth: 16
    implicitHeight: 16

    Rectangle {
        anchors.centerIn: parent

        width: root.diameter
        height: width
        radius: width / 2

        color: root.color
    }
}
