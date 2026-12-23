import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Config"
import "../Controls2/TextTypes"
import "../Components"

PageType {
    id: root

    Connections {
        target: UpdateController

        function onUpdateNotFound() {
            PageController.showNotificationMessage(qsTr("You have the latest version of %1").arg(Qt.application.displayName))
        }

        function onUpdateCheckFailed() {
            PageController.showNotificationMessage(qsTr("Failed to check for updates"))
        }
    }

    FlickableType {
        id: flickable

        anchors.top: parent.top

        contentHeight: content.implicitHeight

        ColumnLayout {
            id: content

            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right

            spacing: 0

            NavigationBarType {
                Layout.fillWidth: true
            }

            Image {
                id: image

                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 153
                Layout.preferredHeight: 131

                source: GC.isAtmosVpn ? "qrc:/atmos/mark.svg" : "qrc:/images/amneziaLogo.svg"
                sourceSize: Qt.size(153 * Screen.devicePixelRatio, 131 * Screen.devicePixelRatio)
                fillMode: Image.PreserveAspectFit
            }

            H1TextType {
                Layout.fillWidth: true
                Layout.topMargin: 12
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                horizontalAlignment: Text.AlignHCenter
                text: GC.isAtmosVpn ? Qt.application.displayName : qsTr("Support Amnezia")
            }

            BodyTextType {
                Layout.fillWidth: true
                Layout.topMargin: 8
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                horizontalAlignment: Text.AlignHCenter
                color: AmneziaStyle.color.textSecondary
                text: GC.isAtmosVpn ? qsTr("AtmosVPN is based on the open-source AmneziaVPN client.")
                                    : qsTr("Amnezia is a free and open-source application. You can support the developers if you like it.")
            }

            ListItemType {
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: GC.isAtmosVpn
                text: qsTr("AtmosVPN source code")
                icon.source: "qrc:/images/controls/github.svg"
                trailingIconSource: "qrc:/images/controls/external-link.svg"
                onClicked: Qt.openUrlExternally("https://github.com/nomadicsoft/amnezia-client")
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: 32
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 24 + PageController.safeAreaBottomMargin

                spacing: 24

                ColumnLayout {
                    Layout.fillWidth: true

                    spacing: 12

                    BodyTextType {
                        Layout.fillWidth: true

                        color: AmneziaStyle.color.textTertiary
                        text: GC.isAtmosVpn ? qsTr("AtmosVPN support") : qsTr("Contacts")
                    }

                    ColumnLayout {
                        Layout.fillWidth: true

                        spacing: 0

                        ListItemType {
                            Layout.fillWidth: true

                            visible: !GC.isAtmosVpn
                            text: qsTr("Telegram group")
                            subtitle: qsTr("To discuss features")
                            icon.source: "qrc:/images/controls/telegram.svg"

                            onClicked: Qt.openUrlExternally(qsTr("https://telegram.me/amnezia_vpn_en"))
                        }

                        ListItemType {
                            Layout.fillWidth: true

                            visible: !GC.isAtmosVpn
                            text: qsTr("Amnezia Hub Telegram Bot")
                            subtitle: qsTr("Ask us anything")
                            icon.source: "qrc:/images/controls/telegram.svg"

                            onClicked: Qt.openUrlExternally("https://telegram.me/amneziahub_bot?start=utm_ioIdiSEUDN")
                        }

                        ListItemType {
                            Layout.fillWidth: true

                            text: GC.isAtmosVpn ? qsTr("info@atmoscompute.com") : qsTr("support@amnezia.org")
                            subtitle: qsTr("For reviews and bug reports")
                            icon.source: "qrc:/images/controls/mail.svg"

                            onClicked: Qt.openUrlExternally(GC.isAtmosVpn ? "mailto:info@atmoscompute.com" : qsTr("mailto:support@amnezia.org"))
                        }

                        ListItemType {
                            Layout.fillWidth: true
                            visible: !GC.isAtmosVpn

                            text: qsTr("GitHub")
                            subtitle: qsTr("Discover the source code")
                            icon.source: "qrc:/images/controls/github.svg"

                            onClicked: Qt.openUrlExternally(qsTr("https://github.com/amnezia-vpn/amnezia-client"))
                        }

                        ListItemType {
                            Layout.fillWidth: true

                            visible: !GC.isAtmosVpn || !IsPlayBuild
                            text: GC.isAtmosVpn ? qsTr("AtmosCompute") : qsTr("Website")
                            subtitle: qsTr("Visit official website")
                            icon.source: GC.isAtmosVpn ? "qrc:/atmos/mark.svg" : "qrc:/images/controls/amnezia.svg"

                            onClicked: Qt.openUrlExternally(GC.isAtmosVpn ? "https://atmoscompute.com/" : LanguageUiController.getCurrentSiteUrl())
                        }
                    }
                }

                ColumnLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: content.width - 32

                    spacing: 12

                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter

                        spacing: 4

                        CaptionTextType {
                            text: SettingsController.getAppVersion()

                            MouseArea {
                                property int clickCount: 0
                                anchors.fill: parent
                                onClicked: {
                                    if (clickCount > 10) {
                                        SettingsController.enableDevMode()
                                    } else {
                                        clickCount++
                                    }
                                }
                            }
                        }

                        IconButtonType {
                            size: IconButtonType.Small
                            icon.source: "qrc:/images/controls/copy.svg"
                            Accessible.name: qsTr("Copy version")

                            onClicked: {
                                GC.copyToClipBoard(SettingsController.getAppVersion())
                                PageController.showNotificationMessage(qsTr("Copied"))
                            }
                        }
                    }

                    ButtonType {
                        id: checkUpdatesButton

                        Layout.alignment: Qt.AlignHCenter
                        Layout.maximumWidth: content.width - 32

                        variant: ButtonType.Text
                        size: ButtonType.Medium
                        visible: UpdateController.updatesEnabled
                        loading: UpdateController.isCheckRunning
                        enabled: !UpdateController.isCheckRunning

                        text: UpdateController.isCheckRunning ? qsTr("Checking...") : qsTr("Check for updates")

                        onClicked: {
                            UpdateController.checkForUpdates()
                        }
                    }

                    ButtonType {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.maximumWidth: content.width - 32

                        visible: GC.isAtmosVpn && Qt.platform.os === "windows"
                        variant: ButtonType.Text
                        size: ButtonType.Medium
                        text: qsTr("Windows downloads")
                        rightImageSource: "qrc:/images/controls/external-link.svg"

                        onClicked: Qt.openUrlExternally("https://atmoscompute.com/vpn#download-windows")
                    }

                    ButtonType {
                        id: privacyPolicyButton

                        Layout.alignment: Qt.AlignHCenter

                        variant: ButtonType.Text
                        size: ButtonType.Medium
                        text: GC.isAtmosVpn ? qsTr("AtmosCompute privacy policy") : qsTr("Privacy Policy")

                        onClicked: {
                            Qt.openUrlExternally(GC.isAtmosVpn ? "https://atmoscompute.com/privacy-policy" : LanguageUiController.getCurrentSiteUrl("policy"))
                        }
                    }
                }
            }
        }
    }
}
