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

PageType {
    id: root
    readonly property var scan: Qt.platform.os === "windows" ? SelfHostedServerScan : null

    onVisibleChanged: if (scan) scan.viewResults(visible)
    Component.onCompleted: if (scan) scan.viewResults(visible)
    Component.onDestruction: if (scan) scan.viewResults(false)

    ListViewType {
        id: servers

        anchors.fill: parent

        header: Column {
            width: servers.width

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

                text: name

                icon.source: ServersUiController.serverHasOutdatedAwgContainer(serverId) ? "qrc:/images/controls/alert-circle.svg" : ""
                icon.color: AmneziaStyle.color.statusWarning

                subtitle: {
                    if (root.scan && root.scan.results[serverId])
                        return root.scan.results[serverId]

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
