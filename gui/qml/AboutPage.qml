import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import ScutClient

Item {
    id: page

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: content.implicitHeight + Theme.pagePad * 2
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: content
            x: Theme.pagePad
            y: Theme.pagePad
            width: Math.min(flick.width - Theme.pagePad * 2, 640)
            spacing: 16

            PageHeader { title: "关于" }

            Card {
                Layout.fillWidth: true
                padding: 26
                spacing: 18

                RowLayout {
                    spacing: 18
                    Rectangle {
                        implicitWidth: 64
                        implicitHeight: 64
                        radius: 18
                        color: Theme.accent
                        Icon {
                            anchors.centerIn: parent
                            name: "app"
                            size: 38
                            color: Theme.onAccent
                        }
                    }
                    ColumnLayout {
                        spacing: 2
                        Text {
                            text: "scutclient"
                            color: Theme.text
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsDisplay
                            font.weight: Font.Bold
                            font.letterSpacing: -0.6
                        }
                        Text {
                            text: "华南理工大学校园网认证客户端"
                            color: Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsLarge
                        }
                    }
                }

                /*Text {
                    Layout.fillWidth: true
                    text: "通过有线网卡完成 802.1X 认证，并维持 Dr.com 心跳保持在线。"
                        + "这个窗口是认证程序的图形前端：负责保存账号、启动和停止认证、显示状态与日志；"
                        + "实际的认证报文由 scutclient 命令行程序收发。"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsBody + 1
                    wrapMode: Text.Wrap
                    lineHeight: 1.35
                }*/

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 24
                    rowSpacing: 10

                    Text { text: "认证程序"; color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBody }
                    Text {
                        Layout.fillWidth: true
                        text: Client.backendFound ? Client.backendPath : "未找到"
                        color: Client.backendFound ? Theme.text : Theme.danger
                        font.family: Client.backendFound ? Theme.monoFamily : Theme.fontFamily
                        font.pixelSize: Theme.fsSmall + 0.5
                        wrapMode: Text.WrapAnywhere
                    }
                    Text { text: "程序类型"; color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBody }
                    Text {
                        text: !Client.backendFound ? "—" : Client.backendIsMock ? "模拟后端（用于测试，不会收发真实报文）" : "scutclient 命令行程序"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsBody
                    }
                    Text { text: "网络权限"; color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBody }
                    Text {
                        text: Theme.windows ? (Client.hasPrivilege ? "以管理员身份运行" : "不是管理员")
                                            : Client.hasPrivilege ? "已具备 cap_net_raw" : "缺少 cap_net_raw"
                        color: Client.hasPrivilege ? Theme.text : Theme.amber
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsBody
                    }
                    Text { text: "许可证"; color: Theme.textMuted; font.family: Theme.fontFamily; font.pixelSize: Theme.fsBody }
                    Text {
                        text: "GNU AGPL v3"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsBody
                    }
                }

                RowLayout {
                    Layout.topMargin: 4
                    spacing: 10
                    AppButton {
                        kind: "secondary"
                        iconName: "external"
                        text: "项目主页"
                        tip: "https://github.com/scutclient/scutclient"
                        onClicked: Qt.openUrlExternally("https://github.com/scutclient/scutclient")
                    }
                    AppButton {
                        kind: "ghost"
                        iconName: "about"
                        text: "许可证全文"
                        onClicked: Qt.openUrlExternally("https://www.gnu.org/licenses/agpl-3.0.html")
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 4
                text: "快捷键：Ctrl+1 至 Ctrl+4 切换页面。"
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
                wrapMode: Text.Wrap
            }
        }
    }
}
