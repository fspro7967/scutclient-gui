pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import ScutClient

Item {
    id: page
    signal navigate(int page)

    readonly property string kind: Theme.stateKind(Client.state)

    readonly property string headline: {
        if (Client.degraded)
            return Client.stateText
        switch (Client.state) {
        case Client.Online: return "已接入校园网"
        case Client.Direct: return "已联网"
        case Client.Starting: return Client.authorizing ? "等待管理员授权" : "正在启动认证程序"
        case Client.Connecting: return "正在寻找认证服务器"
        case Client.Authenticating: return "正在核对账号"
        case Client.Reconnecting: return "连接中断，正在自动重连"
        case Client.Waiting: return "当前时段不允许上网"
        case Client.Stopping: return "正在断开并下线"
        case Client.Error: return "没能连上校园网"
        case Client.NoLink: return "网线已断开"
        default: return "尚未连接"
        }
    }
    readonly property string detail: {
        if (Client.degraded)
            return Client.reachText
        if (Client.detailText !== "")
            return Client.detailText
        if (Client.state === Client.Offline)
            return AppSettings.username === "" ? "先在设置里填写学号和密码。"
                 : Client.backendFound && !Client.hasPrivilege
                   ? (Theme.windows ? "请退出本程序，再以管理员身份运行。"
                                    : "点击“连接”开始认证。首次连接会请求一次管理员授权。")
                 : "点击“连接”，使用下方账号通过有线网卡认证。"
        return ""
    }

    // 错误提示的标题 / 说明 / 操作
    readonly property var errorInfo: {
        switch (Client.errorKind) {
        case 1: if (Theme.windows)
                return { title: "没有管理员权限", hint: "请退出本程序，再右键选择“以管理员身份运行”。", action: "", icon: "shield" }
            return { title: "认证程序缺少网络权限", hint: "授权一次后即可用普通用户身份认证，过程中会要求输入管理员密码。", action: "授权并连接", icon: "shield" }
        case 2: return { title: "账号认证未通过", hint: "检查学号和密码是否正确，或账号是否欠费、是否已在别处登录。", action: "修改账号", icon: "user" }
        case 3: if (AppSettings.autoIface)
                return { title: "网线或网卡不可用", hint: "确认网线已插好，然后重新识别。", action: "重新识别", icon: "refresh" }
            return { title: "网线或网卡不可用", hint: "确认网线已插好，并在设置里选择正确的有线网卡。", action: "选择网卡", icon: "ethernet" }
        case 4: return { title: "认证服务器没有响应", hint: "程序会按退避间隔自动重试。若一直无响应，请确认网线接在校园网端口上。", action: "", icon: "" }
        case 5: return { title: "找不到认证程序", hint: "在设置的“开发者”分组里指定 scutclient 程序的位置。", action: "指定程序", icon: "folder" }
        default: return { title: "认证程序出错", hint: "完整过程记录在日志里。", action: "查看日志", icon: "logs" }
        }
    }
    function errorAction() {
        switch (Client.errorKind) {
        case 1: Client.start(); break
        case 3: if (AppSettings.autoIface) { Client.start(); break }
            page.navigate(1); break
        case 2:
        case 5: page.navigate(1); break
        default: page.navigate(2)
        }
    }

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
            width: flick.width - Theme.pagePad * 2
            spacing: 16

            PageHeader {
                title: "概览"
                Chip {
                    visible: Client.backendIsMock
                    text: "模拟模式（" + AppSettings.mockScenario + "）"
                    iconName: "code"
                    tone: Theme.accent
                }
            }

            // ---------- 主视觉：状态环 + 操作 ----------
            Card {
                Layout.fillWidth: true
                elevated: true
                padding: 26

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 34

                    StatusDial {
                        size: 224
                        Layout.alignment: Qt.AlignVCenter
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 0

                        Text {
                            Layout.fillWidth: true
                            text: page.headline
                            color: Theme.text
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsHeadline
                            font.weight: Font.Bold
                            font.letterSpacing: -0.3
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 6
                            visible: text !== ""
                            text: page.detail
                            color: Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsBody + 1
                            wrapMode: Text.Wrap
                            lineHeight: 1.2
                        }

                        // 账号与网卡
                        GridLayout {
                            Layout.topMargin: 18
                            columns: 2
                            columnSpacing: 14
                            rowSpacing: 6
                            Text {
                                text: "账号"
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fsSmall
                            }
                            Text {
                                Layout.fillWidth: true
                                text: AppSettings.username !== "" ? AppSettings.username : "未设置"
                                color: AppSettings.username !== "" ? Theme.text : Theme.textFaint
                                font.family: Theme.monoFamily
                                font.pixelSize: Theme.fsBody
                                elide: Text.ElideRight
                            }
                            Text {
                                text: "网卡"
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fsSmall
                            }
                            Text {
                                Layout.fillWidth: true
                                text: Client.running && Client.activeIface !== ""
                                        ? Client.activeIfaceName + (Client.activeProfile !== "" ? " · " + Client.activeProfile : "")
                                    : AppSettings.autoIface ? "自动识别" : InterfaceModel.displayName(AppSettings.iface)
                                color: Theme.text
                                font.family: Client.running || !AppSettings.autoIface ? Theme.monoFamily : Theme.fontFamily
                                font.pixelSize: Theme.fsBody
                                elide: Text.ElideRight
                            }
                            // 上线后定时 ping 的结果
                            Text {
                                visible: Client.intranetText !== ""
                                text: "内网"
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fsSmall
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: Client.intranetText !== ""
                                text: Client.intranetText
                                color: Theme.text
                                font.family: Theme.monoFamily
                                font.pixelSize: Theme.fsBody
                                elide: Text.ElideRight
                            }
                            Text {
                                visible: Client.internetText !== ""
                                text: "外网"
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fsSmall
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: Client.internetText !== ""
                                text: Client.internetText
                                color: Theme.text
                                font.family: Theme.monoFamily
                                font.pixelSize: Theme.fsBody
                                elide: Text.ElideRight
                            }
                        }

                        RowLayout {
                            Layout.topMargin: 22
                            spacing: 10
                            AppButton {
                                id: connectButton
                                implicitHeight: 42
                                Layout.preferredWidth: Math.max(implicitWidth, 150)
                                kind: Client.running ? "secondary" : "primary"
                                iconName: "power"
                                iconSize: 17
                                font.pixelSize: Theme.fsLarge
                                text: Client.state === Client.Stopping ? "正在断开"
                                    : Client.authorizing ? "等待授权"
                                    : Client.state === Client.Starting ? "正在启动"
                                    : Client.running ? "断开连接" : "连接"
                                loading: Client.busy
                                enabled: !Client.busy && (Client.running || Client.backendFound)
                                onClicked: Client.toggle()
                            }
                            AppButton {
                                visible: !Client.running
                                implicitHeight: 42
                                kind: "ghost"
                                iconName: "logout"
                                text: "强制下线"
                                enabled: !Client.busy && Client.backendFound
                                tip: "向交换机发送下线报文，释放上次未正常结束的会话"
                                onClicked: Client.logoff()
                            }
                        }
                    }
                }
            }

            // ---------- 提示 ----------
            Banner {
                Layout.fillWidth: true
                visible: Client.errorText !== "" && Client.state !== Client.Online && Client.state !== Client.NoLink // 上方已说明
                tone: Client.state === Client.Error ? Theme.danger : Theme.amber
                title: page.errorInfo.title
                body: Client.errorText.replace(/[。.]$/, "") + "。" + page.errorInfo.hint
                actionText: page.errorInfo.action
                actionIcon: page.errorInfo.icon
                onAction: page.errorAction()
            }
            Banner {
                Layout.fillWidth: true
                visible: !Client.backendFound && Client.errorKind !== 5
                tone: Theme.danger
                iconName: "folder"
                title: "找不到认证程序"
                body: "在设置的“开发者”分组里指定 scutclient 程序的位置。"
                actionText: "去设置"
                onAction: page.navigate(1)
            }

            // ---------- 数据条 ----------
            Card {
                id: strip
                Layout.fillWidth: true
                padding: 0
                spacing: 0
                readonly property int cols: width > 640 ? 4 : 2

                GridLayout {
                    id: grid
                    Layout.fillWidth: true
                    columns: strip.cols
                    columnSpacing: 0
                    rowSpacing: 0

                    function hasRight(i) { return (i % strip.cols) !== strip.cols - 1 }
                    function hasBottom(i) { return i < 8 - strip.cols }

                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "globe"
                        label: "本机 IP"
                        value: Client.localIp
                        dividerRight: grid.hasRight(0); dividerBottom: grid.hasBottom(0)
                        firstColumn: 0 % strip.cols === 0; lastColumn: 0 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "ethernet"
                        label: "MAC 地址"
                        value: Client.mac
                        dividerRight: grid.hasRight(1); dividerBottom: grid.hasBottom(1)
                        firstColumn: 1 % strip.cols === 0; lastColumn: 1 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "server"
                        label: "认证服务器"
                        value: Client.serverIp !== "" ? Client.serverIp : AppSettings.udpServer
                        valueColor: Client.serverIp !== "" ? Theme.text : Theme.textMuted
                        dividerRight: grid.hasRight(2); dividerBottom: grid.hasBottom(2)
                        firstColumn: 2 % strip.cols === 0; lastColumn: 2 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "globe"
                        label: "DNS"
                        value: Client.dns !== "" ? Client.dns : AppSettings.dns
                        valueColor: Client.dns !== "" ? Theme.text : Theme.textMuted
                        dividerRight: grid.hasRight(3); dividerBottom: grid.hasBottom(3)
                        firstColumn: 3 % strip.cols === 0; lastColumn: 3 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "pulse"
                        label: "心跳"
                        value: Client.heartbeatCount > 0 ? Client.heartbeatCount + " 次" : ""
                        sub: Client.heartbeatCount > 0 ? "上次 " + Qt.formatTime(Client.lastHeartbeat, "HH:mm:ss") : ""
                        dividerRight: grid.hasRight(4); dividerBottom: grid.hasBottom(4)
                        firstColumn: 4 % strip.cols === 0; lastColumn: 4 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "repeat"
                        label: "本次重连"
                        value: Client.running || Client.retryCount > 0 ? Client.retryCount + " 次" : ""
                        valueColor: Client.retryCount > 0 ? Theme.amber : Theme.text
                        dividerRight: grid.hasRight(5); dividerBottom: grid.hasBottom(5)
                        firstColumn: 5 % strip.cols === 0; lastColumn: 5 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "monitor"
                        label: "主机名"
                        value: Client.hostname !== "" ? Client.hostname : AppSettings.hostname
                        dividerRight: grid.hasRight(6); dividerBottom: grid.hasBottom(6)
                        firstColumn: 6 % strip.cols === 0; lastColumn: 6 % strip.cols === strip.cols - 1
                    }
                    InfoCell {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        iconName: "clock"
                        label: "在线时长"
                        value: page.kind === "online" ? Client.formatDuration(Client.onlineSeconds) : ""
                        valueColor: Theme.online
                        dividerRight: grid.hasRight(7); dividerBottom: grid.hasBottom(7)
                        firstColumn: 7 % strip.cols === 0; lastColumn: 7 % strip.cols === strip.cols - 1
                    }
                }
            }

            // ---------- 服务器消息 ----------
            Card {
                Layout.fillWidth: true
                visible: Client.serverMessage !== ""
                padding: 16
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Icon {
                        Layout.alignment: Qt.AlignTop
                        name: "message"
                        size: 18
                        color: Theme.accent
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        Text {
                            text: "服务器消息"
                            color: Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsSmall
                        }
                        Text {
                            Layout.fillWidth: true
                            text: Client.serverMessage
                            color: Theme.text
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsBody + 1
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                    }
                }
            }

            // ---------- 最近日志 ----------
            Card {
                Layout.fillWidth: true
                padding: 16
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: 4
                        text: "最近日志"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fsLarge
                        font.weight: Font.DemiBold
                    }
                    AppButton {
                        kind: "ghost"
                        implicitHeight: 28
                        text: "查看全部"
                        iconName: "chevron-right"
                        LayoutMirroring.enabled: true
                        LayoutMirroring.childrenInherit: true
                        onClicked: page.navigate(2)
                    }
                }

                ListView {
                    id: preview
                    Layout.fillWidth: true
                    Layout.preferredHeight: count > 0 ? Math.min(count, 6) * 24 : 0
                    visible: count > 0
                    interactive: false
                    clip: true
                    model: LogModel
                    reuseItems: true
                    delegate: LogLine {
                        width: ListView.view.width
                        height: 24
                    }
                    onCountChanged: Qt.callLater(preview.positionViewAtEnd)
                    Component.onCompleted: positionViewAtEnd()
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.bottomMargin: 4
                    visible: preview.count === 0
                    text: "还没有日志。连接后，认证的每一步都会记录在这里。"
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsBody
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}
