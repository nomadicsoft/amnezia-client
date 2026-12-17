import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import SortFilterProxyModel 0.2

import PageEnum 1.0
import ContainerProps 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"
import "../Components"
import "../Components/CloudLocation.js" as CloudLocation

PageType {
    id: root
    readonly property var scan: typeof SelfHostedServerScan !== "undefined" ? SelfHostedServerScan : null

    onVisibleChanged: if (scan) scan.viewResults(visible)
    Component.onCompleted: if (scan) scan.viewResults(visible)
    Component.onDestruction: if (scan) scan.viewResults(false)

    ListViewType {
        id: servers
        property bool userScrolled: false
        onMovementStarted: userScrolled = true

        anchors.fill: parent

        header: Column {
            width: servers.width
            onHeightChanged: {
                if (!servers.userScrolled || servers.atYBeginning)
                    Qt.callLater(servers.positionViewAtBeginning)
            }

            NavigationBarType {
                width: parent.width
                title: qsTr("Servers")
            }

            ServerCheckControls {
                width: parent.width
                visible: root.scan !== null
                scan: root.scan
            }
        }

        model: ServersModel

        delegate: Item {
            implicitWidth: servers.width
            implicitHeight: server.implicitHeight

            ListItemType {
                id: server

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 16
                anchors.rightMargin: 16

                readonly property var cloud: typeof CloudAccountController !== "undefined" ? CloudAccountController.serverDetails[serverId] : null
                flagCode: CloudLocation.flag(cloud)
                overline: CloudLocation.description(cloud)
                text: root.scan && root.scan.connectedServerId === serverId
                      ? name + " · " + qsTranslate("ConnectionUiController", "Connected") : name

                icon.source: ServersUiController.serverHasOutdatedAwgContainer(serverId) ? "qrc:/images/controls/alert-circle.svg" : ""
                icon.color: AmneziaStyle.color.statusWarning

                readonly property string checkResult: root.scan ? root.scan.results[serverId] || "" : ""
                readonly property string details: {
                    var servicesNameString = ""
                    var servicesName = ServersUiController.getAllInstalledServicesName(index)
                    for (var i = 0; i < servicesName.length; i++) {
                        servicesNameString += servicesName[i] + " · "
                    }

                    if (ServersUiController.isServerFromApi(serverId)) {
                        return servicesNameString + serverDescription
                    } else {
                        return servicesNameString + hostName
                    }
                }
                subtitle: checkResult ? checkResult + (healthDot.lastChecked ? "\n" + healthDot.lastChecked : "")
                                      : details + (healthDot.visible ? "\n" + healthDot.summary : "")
                ServerHealthBadge {
                    id: healthDot
                    visible: !!root.scan && !isServerFromGatewayApi
                    supported: backgroundCheckSupported
                    blocked: !!root.scan && root.scan.blocked
                    observation: root.scan ? root.scan.health[serverId] : undefined
                }
                trailingIconSource: "qrc:/images/controls/chevron-right.svg"

                onClicked: {
                    ServersUiController.setProcessedServerId(serverId)

                    if (ServersUiController.isServerFromApi(ServersUiController.processedServerId)) {
                        PageController.showBusyIndicator(true)
                        let result = SubscriptionUiController.getAccountInfo(ServersUiController.processedServerId, false)
                        PageController.showBusyIndicator(false)
                        if (!result) {
                            return
                        }

                        PageController.goToPage(PageEnum.PageSettingsApiServerInfo)
                    } else {
                        PageController.goToPage(PageEnum.PageSettingsServerInfo)
                    }
                }
            }
        }

        footer: Item {
            width: servers.width
            height: 16 + PageController.safeAreaBottomMargin
        }
    }
}
