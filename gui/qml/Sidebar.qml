pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import ScutClient

Rectangle {
    id: root
    property int currentPage: 0
    signal navigate(int page)

    implicitWidth: 216
    color: Theme.sidebar

    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: Theme.line
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        anchors.topMargin: 20
        spacing: 4

        // 品牌
        RowLayout {
            Layout.leftMargin: 6
            Layout.bottomMargin: 22
            spacing: 11
            Rectangle {
                implicitWidth: 34
                implicitHeight: 34
                radius: 10
                color: Theme.accent
                Icon {
                    anchors.centerIn: parent
                    name: "app"
                    size: 20
                    color: Theme.onAccent
                }
            }
            ColumnLayout {
                spacing: 0
                Text {
                    text: "scutclient"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsLarge + 1
                    font.weight: Font.Bold
                    font.letterSpacing: -0.2
                }
                Text {
                    text: "华工校园网认证"
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsCaption + 0.5
                }
            }
        }

        Repeater {
            model: [
                { icon: "overview", text: "概览" },
                { icon: "settings", text: "设置" },
                { icon: "logs", text: "日志" },
                { icon: "about", text: "关于" }
            ]
            delegate: NavButton {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                iconName: modelData.icon
                text: modelData.text
                active: root.currentPage === index
                shortcutHint: "Ctrl+" + (index + 1)
                onClicked: root.navigate(index)
            }
        }

        Item { Layout.fillHeight: true }

        // 底部：连接状态速览（每个页面都能看到）
        Rectangle {
            id: statusBox
            Layout.fillWidth: true
            implicitHeight: statusCol.implicitHeight + 22
            radius: Theme.radius + 2
            color: Theme.dark ? Qt.alpha(Theme.surface, 0.7) : Theme.surface
            border.width: 1
            border.color: Theme.line
            readonly property color tone: Theme.stateColor(Client.state)

            ColumnLayout {
                id: statusCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 3
                RowLayout {
                    spacing: 8
                    Item {
                        implicitWidth: 10
                        implicitHeight: 10
                        Rectangle {
                            anchors.centerIn: parent
                            width: 8
                            height: 8
                            radius: 4
                            color: statusBox.tone
                            Behavior on color { ColorAnimation { duration: 300 } }
                        }
                        Rectangle {
                            id: halo
                            anchors.centerIn: parent
                            width: 8
                            height: width
                            radius: width / 2
                            color: "transparent"
                            border.width: 1.5
                            border.color: statusBox.tone
                            opacity: 0
                            visible: Theme.stateKind(Client.state) === "busy"
                            SequentialAnimation on width {
                                running: halo.visible && (halo.Window.visibility !== Window.Hidden && halo.Window.visibility !== Window.Minimized)
                                loops: Animation.Infinite
                                NumberAnimation { from: 8; to: 18; duration: 1200; easing.type: Easing.OutCubic }
                            }
                            SequentialAnimation on opacity {
                                running: halo.visible && (halo.Window.visibility !== Window.Hidden && halo.Window.visibility !== Window.Minimized)
                                loops: Animation.Infinite
                                NumberAnimation { from: 0.8; to: 0; duration: 1200 }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: Client.stateText
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsBody
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    text: Client.state === Client.Online ? Client.formatDuration(Client.onlineSeconds)
                        : (AppSettings.username !== "" ? AppSettings.username : "未设置账号")
                    color: Theme.textMuted
                    font.family: Client.state === Client.Online ? Theme.monoFamily : Theme.fontFamily
                    font.pixelSize: Theme.fsSmall
                    font.features: { "tnum": 1 }
                    elide: Text.ElideRight
                }
            }
        }

        // 主题快速切换
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            spacing: 4
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 6
                text: "外观"
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
            }
            Repeater {
                model: [
                    { value: "system", icon: "monitor", tip: "跟随系统" },
                    { value: "light", icon: "sun", tip: "浅色" },
                    { value: "dark", icon: "moon", tip: "深色" }
                ]
                delegate: AppButton {
                    id: themeButton
                    required property var modelData
                    kind: "quiet"
                    iconName: modelData.icon
                    iconSize: 15
                    implicitHeight: 28
                    tip: modelData.tip
                    readonly property bool selected: AppSettings.theme === modelData.value
                    fg: selected ? Theme.accent : (hovered ? Theme.text : Theme.textFaint)
                    background: Rectangle {
                        radius: Theme.radiusSmall
                        color: themeButton.selected ? Theme.accentSoft : themeButton.hovered ? Theme.hover : "transparent"
                    }
                    onClicked: AppSettings.theme = modelData.value
                }
            }
        }
    }
}
