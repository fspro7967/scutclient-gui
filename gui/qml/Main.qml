import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import ScutClient

ApplicationWindow {
    id: window

    // 由 C++（--screenshot --page / --theme）或导航设置
    property int currentPage: 0
    property string themeOverride: ""

    width: 980
    height: 660
    minimumWidth: 820
    minimumHeight: 560
    visible: true
    title: Client.state === Client.Online || Client.state === Client.NoLink ? "scutclient · " + Client.stateText : "scutclient"
    color: Theme.bg
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsBody

    Binding {
        target: Theme
        property: "themeOverride"
        value: window.themeOverride
    }

    onClosing: (close) => {
        if (AppSettings.minimizeToTray && Tray.available) {
            close.accepted = false
            hide()
        } else {
            Qt.quit() // 有托盘时 quitOnLastWindowClosed 为 false，需显式退出（会先停止后端并下线）
        }
    }

    function go(page) {
        currentPage = Math.max(0, Math.min(3, page))
    }

    onCurrentPageChanged: pageEnter.restart()

    Shortcut { sequence: "Ctrl+1"; onActivated: window.go(0) }
    Shortcut { sequence: "Ctrl+2"; onActivated: window.go(1) }
    Shortcut { sequence: "Ctrl+3"; onActivated: window.go(2) }
    Shortcut { sequence: "Ctrl+4"; onActivated: window.go(3) }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Sidebar {
            Layout.fillHeight: true
            currentPage: window.currentPage
            onNavigate: (page) => window.go(page)
        }

        StackLayout {
            id: stack
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.currentPage
            transform: Translate { id: stackShift }

            OverviewPage { onNavigate: (page) => window.go(page) }
            SettingsPage {}
            LogPage {}
            AboutPage {}
        }
    }

    // 页面切换：淡入 + 轻微上移
    ParallelAnimation {
        id: pageEnter
        NumberAnimation { target: stack; property: "opacity"; from: 0.0; to: 1.0; duration: 200; easing.type: Easing.OutCubic }
        NumberAnimation { target: stackShift; property: "y"; from: 8; to: 0; duration: 240; easing.type: Easing.OutCubic }
    }

    // 应用内通知（上线、掉线、认证失败）
    Toast { id: toast }
    Connections {
        target: Client
        function onNotify(title, body) {
            toast.show(title, body)
        }
    }
}
