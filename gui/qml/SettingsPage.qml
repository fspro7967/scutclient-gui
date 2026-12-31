pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import ScutClient

Item {
    id: page

    property bool advancedOpen: false
    property bool showPassword: false

    // validate() 不是属性：显式依赖相关字段，使其在任何输入后重新计算
    readonly property var issues: {
        AppSettings.username; AppSettings.password; AppSettings.dns; AppSettings.hostname;
        AppSettings.udpServer; AppSettings.clientVersion; AppSettings.hash; AppSettings.netTime;
        AppSettings.iface; AppSettings.autoIface; AppSettings.debugLevel
        return AppSettings.validate()
    }

    // 读取当前所选网卡的运行状态
    Repeater {
        id: ifaceProbe
        model: InterfaceModel
        delegate: Item {
            required property string name
            required property bool isRunning
        }
    }
    readonly property int ifaceStatus: {   // -1 未找到, 0 未连接, 1 已连接
        ifaceProbe.count; InterfaceModel.count; AppSettings.iface   // 依赖项：刷新网卡后重新求值
        for (let i = 0; i < ifaceProbe.count; ++i) {
            const it = ifaceProbe.itemAt(i)
            if (it && it.name === AppSettings.iface)
                return it.isRunning ? 1 : 0
        }
        return -1
    }

    FileDialog {
        id: backendDialog
        title: "选择 scutclient 认证程序"
        fileMode: FileDialog.OpenFile
        onAccepted: {
            AppSettings.backendPath = decodeURIComponent(selectedFile.toString().replace(/^file:\/\//, ""))
            Client.refreshBackend()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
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
                    title: "设置"
                    subtitle: "修改后自动保存"
                }

                Banner {
                    Layout.fillWidth: true
                    visible: Client.running && Client.state !== Client.Direct
                    tone: Theme.accent
                    iconName: "about"
                    title: "认证正在进行"
                    body: "除身份外，这里的修改会在下次连接时生效。"
                }

                // ---------- 账号 ----------
                Card {
                    Layout.fillWidth: true
                    spacing: 14
                    SectionHeader {
                        iconName: "user"
                        title: "账号"
                        description: "校园网的学号（或工号）和密码"
                    }
                    FormRow {
                        label: "用户名"
                        AppTextField {
                            Layout.fillWidth: true
                            leadingIcon: "user"
                            placeholderText: "学号"
                            text: AppSettings.username
                            invalid: AppSettings.username === ""
                            onTextEdited: AppSettings.username = text
                        }
                    }
                    FormRow {
                        label: "密码"
                        AppTextField {
                            Layout.fillWidth: true
                            leadingIcon: "lock"
                            placeholderText: "校园网密码"
                            echoMode: page.showPassword ? TextInput.Normal : TextInput.Password
                            passwordCharacter: "•"
                            text: AppSettings.password
                            invalid: AppSettings.password === ""
                            actionIcon: page.showPassword ? "eye-off" : "eye"
                            actionTip: page.showPassword ? "隐藏密码" : "显示密码"
                            onActionClicked: page.showPassword = !page.showPassword
                            onTextEdited: AppSettings.password = text
                        }
                    }
                    FormRow {
                        label: "身份"
                        hint: AppSettings.identity === "undergraduate"
                              ? "每天 0:00 自动断开，6:00 自动重连；修改立即生效"
                              : "全天不断网；修改立即生效"
                        Item { Layout.fillWidth: true }
                        SegmentedControl {
                            value: AppSettings.identity
                            options: [
                                { value: "undergraduate", text: "本科生" },
                                { value: "graduate", text: "研究生" }
                            ]
                            onActivated: (v) => AppSettings.identity = v
                        }
                    }
                    FormRow {
                        label: "记住密码"
                        //hint: "关闭后密码只保留到退出程序"
                        Item { Layout.fillWidth: true }
                        AppSwitch {
                            checked: AppSettings.rememberPassword
                            onToggled: AppSettings.rememberPassword = checked
                        }
                    }
                }

                // ---------- 网络 ----------
                Card {
                    Layout.fillWidth: true
                    spacing: 14
                    SectionHeader {
                        iconName: "ethernet"
                        title: "网络"
                        description: "服务器地址一般无需修改"
                    }
                    FormRow {
                        label: "自动识别网卡"
                        hint: "按连接状态、IP、DNS 和名称挑选，没有响应时自动换下一块"
                        Item { Layout.fillWidth: true }
                        AppSwitch {
                            checked: AppSettings.autoIface
                            onToggled: AppSettings.autoIface = checked
                        }
                    }
                    FormRow {
                        // Windows 每块网卡只有一套 IP 配置，没有可切换的
                        visible: !Theme.windows
                        label: "自动切换网络配置"
                        hint: "从系统已保存的有线和拨号配置里挑选并启用，不成功会恢复原状"
                        Item { Layout.fillWidth: true }
                        AppSwitch {
                            checked: AppSettings.autoProfile
                            onToggled: AppSettings.autoProfile = checked
                        }
                    }
                    FormRow {
                        visible: !AppSettings.autoIface
                        label: "网卡"
                        AppComboBox {
                            id: ifaceBox
                            Layout.fillWidth: true
                            model: InterfaceModel
                            textRole: "label"
                            valueRole: "name"
                            currentIndex: { InterfaceModel.count; return InterfaceModel.indexOf(AppSettings.iface) }
                            fallbackText: AppSettings.iface + "（未找到这个网卡）"
                            dotColor: page.ifaceStatus === 1 ? Theme.online
                                    : page.ifaceStatus === 0 ? Theme.idle : Theme.danger
                            onActivated: AppSettings.iface = currentValue
                        }
                        AppButton {
                            iconName: "refresh"
                            tip: "重新扫描网卡"
                            onClicked: InterfaceModel.refresh()
                        }
                    }
                    FormRow {
                        label: "认证服务器"
                        hint: "Dr.com UDP 服务器"
                        AppTextField {
                            Layout.fillWidth: true
                            mono: true
                            placeholderText: "202.38.210.131"
                            text: AppSettings.udpServer
                            onTextEdited: AppSettings.udpServer = text
                        }
                    }
                    FormRow {
                        label: "DNS"
                        AppTextField {
                            Layout.fillWidth: true
                            mono: true
                            placeholderText: "222.201.130.30"
                            text: AppSettings.dns
                            onTextEdited: AppSettings.dns = text
                        }
                    }
                    FormRow {
                        label: "主机名"
                        hint: "上报给认证服务器"
                        AppTextField {
                            Layout.fillWidth: true
                            text: AppSettings.hostname
                            onTextEdited: AppSettings.hostname = text
                        }
                    }
                }

                // ---------- 高级 ----------
                Card {
                    Layout.fillWidth: true
                    spacing: 14

                    AbstractButton {
                        id: advToggle
                        Layout.fillWidth: true
                        implicitHeight: advHeader.implicitHeight
                        hoverEnabled: true
                        onClicked: page.advancedOpen = !page.advancedOpen
                        contentItem: RowLayout {
                            id: advHeader
                            spacing: 12
                            SectionHeader {
                                iconName: "sliders"
                                title: "高级"
                                description: "客户端版本、时段限制、钩子命令与日志级别"
                            }
                            Icon {
                                name: "chevron-down"
                                size: 18
                                color: advToggle.hovered ? Theme.text : Theme.textMuted
                                rotation: page.advancedOpen ? 180 : 0
                                Behavior on rotation { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                            }
                        }
                        background: Item {}
                    }

                    ColumnLayout {
                        id: advBody
                        Layout.fillWidth: true
                        visible: page.advancedOpen
                        spacing: 14
                        opacity: page.advancedOpen ? 1 : 0
                        Behavior on opacity { NumberAnimation { duration: 180 } }

                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }

                        FormRow {
                            label: "客户端版本"
                            //hint: "十六进制"
                            AppTextField {
                                Layout.fillWidth: true
                                mono: true
                                text: AppSettings.clientVersion
                                onTextEdited: AppSettings.clientVersion = text
                            }
                        }
                        FormRow {
                            label: "Hash"
                            AppTextField {
                                Layout.fillWidth: true
                                mono: true
                                text: AppSettings.hash
                                onTextEdited: AppSettings.hash = text
                            }
                        }
                        FormRow {
                            label: "允许上网时间"
                            hint: "形如 6:10，留空不限制"
                            AppTextField {
                                Layout.preferredWidth: 140
                                mono: true
                                placeholderText: "H:MM"
                                text: AppSettings.netTime
                                onTextEdited: AppSettings.netTime = text
                            }
                            Item { Layout.fillWidth: true }
                        }
                        FormRow {
                            label: "上线后执行"
                            hint: Theme.windows ? "会以管理员身份运行" : ""
                            AppTextField {
                                Layout.fillWidth: true
                                mono: true
                                leadingIcon: "terminal"
                                placeholderText: "不执行"
                                text: AppSettings.onlineHook
                                onTextEdited: AppSettings.onlineHook = text
                            }
                        }
                        FormRow {
                            label: "下线后执行"
                            hint: Theme.windows ? "会以管理员身份运行" : ""
                            AppTextField {
                                Layout.fillWidth: true
                                mono: true
                                leadingIcon: "terminal"
                                placeholderText: "不执行"
                                text: AppSettings.offlineHook
                                onTextEdited: AppSettings.offlineHook = text
                            }
                        }
                        FormRow {
                            label: "日志级别"
                            AppComboBox {
                                Layout.preferredWidth: 200
                                // 界面状态依赖“信息”级别的日志，所以不提供更低的级别
                                model: ["信息（默认）", "调试", "跟踪（含报文）"]
                                currentIndex: Math.max(0, Math.min(2, AppSettings.debugLevel - 2))
                                onActivated: (i) => AppSettings.debugLevel = i + 2
                            }
                            Item { Layout.fillWidth: true }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }
                            AppButton {
                                kind: "ghost"
                                iconName: "refresh"
                                text: "恢复默认高级设置"
                                onClicked: AppSettings.resetAdvanced()
                            }
                        }
                    }
                }

                // ---------- 应用 ----------
                Card {
                    Layout.fillWidth: true
                    spacing: 14
                    SectionHeader {
                        iconName: "app"
                        title: "应用"
                    }
                    FormRow {
                        label: "启动时自动连接"
                        //hint: "打开程序后立即开始认证"
                        Item { Layout.fillWidth: true }
                        AppSwitch {
                            checked: AppSettings.autoConnect
                            onToggled: AppSettings.autoConnect = checked
                        }
                    }
                    FormRow {
                        label: "关闭到托盘"
                        //hint: Tray.available ? "关窗后在后台保持在线" : "当前桌面没有系统托盘"
                        Item { Layout.fillWidth: true }
                        AppSwitch {
                            enabled: Tray.available
                            checked: AppSettings.minimizeToTray
                            onToggled: AppSettings.minimizeToTray = checked
                        }
                    }
                    FormRow {
                        label: "外观"
                        Item { Layout.fillWidth: true }
                        SegmentedControl {
                            value: AppSettings.theme
                            options: [
                                { value: "system", text: "跟随系统", icon: "monitor" },
                                { value: "light", text: "浅色", icon: "sun" },
                                { value: "dark", text: "深色", icon: "moon" }
                            ]
                            onActivated: (v) => AppSettings.theme = v
                        }
                    }
                }

                // ---------- 开发者 ----------
                Card {
                    Layout.fillWidth: true
                    spacing: 14
                    SectionHeader {
                        iconName: "code"
                        title: "开发者"
                        //description: "认证程序的位置与网络权限"
                    }
                    FormRow {
                        label: "认证程序"
                        hint: "留空则自动查找"
                        AppTextField {
                            Layout.fillWidth: true
                            mono: true
                            placeholderText: "自动查找 scutclient"
                            text: AppSettings.backendPath
                            onTextEdited: AppSettings.backendPath = text
                            onEditingFinished: Client.refreshBackend()
                        }
                        AppButton {
                            iconName: "folder"
                            text: "浏览"
                            onClicked: backendDialog.open()
                        }
                    }
                    FormRow {
                        label: "正在使用"
                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 8
                            text: Client.backendFound ? Client.backendPath : "没有找到可用的认证程序"
                            color: Client.backendFound ? Theme.text : Theme.danger
                            font.family: Client.backendFound ? Theme.monoFamily : Theme.fontFamily
                            font.pixelSize: Theme.fsSmall + 0.5
                            wrapMode: Text.WrapAnywhere
                        }
                        Chip {
                            Layout.topMargin: 4
                            visible: Client.backendIsMock
                            text: "模拟后端"
                            tone: Theme.accent
                        }
                    }
                    FormRow {
                        label: "网络权限"
                        hint: Theme.windows ? "需要以管理员身份运行" : "cap_net_raw"
                        Chip {
                            Layout.topMargin: 5
                            text: Client.hasPrivilege ? "已具备" : "缺少权限"
                            iconName: Client.hasPrivilege ? "check" : "alert"
                            tone: Client.hasPrivilege ? Theme.online : Theme.amber
                        }
                        Item { Layout.fillWidth: true }
                        AppButton {
                            visible: !Client.hasPrivilege && Client.backendFound && !Theme.windows
                            iconName: "shield"
                            text: "授予权限"
                            tip: "通过 pkexec 执行 setcap，需要管理员密码"
                            onClicked: Client.grantPrivilege()
                        }
                        AppButton {
                            iconName: "refresh"
                            tip: "重新检测"
                            onClicked: Client.refreshBackend()
                        }
                    }
                    FormRow {
                        visible: Client.backendIsMock
                        label: "模拟场景"
                        hint: "下次连接时生效"
                        AppComboBox {
                            id: scenarioBox
                            Layout.preferredWidth: 220
                            model: AppSettings.mockScenarios()
                            currentIndex: model.indexOf(AppSettings.mockScenario)
                            onActivated: AppSettings.mockScenario = currentText
                        }
                        Item { Layout.fillWidth: true }
                    }
                }
            }
        }

        // ---------- 底栏：校验结果 ----------
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: footer.implicitHeight + 22
            color: page.issues.length > 0 ? Qt.alpha(Theme.amber, Theme.dark ? 0.09 : 0.08) : Theme.bg
            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: page.issues.length > 0 ? Qt.alpha(Theme.amber, 0.35) : Theme.line
            }
            RowLayout {
                id: footer
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Theme.pagePad
                anchors.rightMargin: Theme.pagePad
                spacing: 10
                Icon {
                    Layout.alignment: Qt.AlignTop
                    name: page.issues.length > 0 ? "alert" : "check"
                    size: 16
                    color: page.issues.length > 0 ? Theme.amber : Theme.online
                }
                Text {
                    Layout.fillWidth: true
                    text: page.issues.length > 0 ? page.issues.join("；") : "设置已保存"
                    color: page.issues.length > 0 ? Theme.text : Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsSmall + 0.5
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}
