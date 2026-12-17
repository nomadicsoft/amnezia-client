import QtQuick

import Style 1.0
import "../Controls2"

DotBadgeType {
    id: root

    property var observation
    property bool supported: true
    property bool blocked: false
    property string checkResult: ""
    readonly property var online: supported && observation ? observation.online : undefined
    readonly property string outcome: {
        if (!supported)
            return qsTr("Check unavailable")
        if (observation && observation.unavailable)
            return checkResult || qsTr("Check unavailable")
        if (online === true)
            return qsTr("Internet verified")
        if (online === false)
            return checkResult || qsTr("Check failed")
        if (observation && observation.stale)
            return qsTr("Result expired")
        if (blocked)
            return qsTr("Check unavailable")
        if (checkResult)
            return checkResult
        return qsTr("Not checked yet")
    }
    readonly property string lastChecked: {
        if (!supported || !observation || !observation.checkedAt)
            return ""
        const time = new Date(observation.checkedAt).toLocaleString(Qt.locale(), Locale.ShortFormat)
        return qsTr("Last checked %1").arg(time)
    }
    readonly property string summary: lastChecked ? outcome + " · " + lastChecked : outcome

    diameter: 10
    color: online === true ? AmneziaStyle.color.statusSuccess
                         : online === false ? AmneziaStyle.color.statusDestructive : AmneziaStyle.color.textTertiary
    Accessible.ignored: true
}
