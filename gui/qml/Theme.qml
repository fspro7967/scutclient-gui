pragma Singleton
import QtQuick
import ScutClient

// 设计令牌：颜色 / 字号 / 圆角 / 间距。亮暗两套。
// 方向：“链路监视台”——墨蓝底色上的安静仪表，唯一的视觉重点是概览页的刻度状态环。
QtObject {
    id: theme

    // Main.qml 通过 Binding 写入（--theme 覆盖，不保存）
    property string themeOverride: ""

    readonly property string mode: themeOverride !== "" ? themeOverride : AppSettings.theme
    readonly property bool dark: mode === "dark"
                                 || (mode !== "light" && Qt.styleHints.colorScheme === Qt.ColorScheme.Dark)

    // 界面文案随系统不同之处（权限、命令的执行方式等）
    readonly property bool windows: Qt.platform.os === "windows"

    // ---------- 字体 ----------
    readonly property var _families: Qt.fontFamilies()
    function _pick(list, fallback) {
        for (let i = 0; i < list.length; ++i)
            if (_families.indexOf(list[i]) >= 0)
                return list[i]
        return fallback
    }
    readonly property string fontFamily: _pick(["HarmonyOS Sans SC", "Noto Sans CJK SC", "Source Han Sans SC",
                                                "Noto Sans SC", "WenQuanYi Micro Hei", "Microsoft YaHei UI"],
                                               Qt.application.font.family)
    readonly property string monoFamily: _pick(["JetBrains Mono", "Cascadia Mono", "Noto Sans Mono",
                                                "DejaVu Sans Mono", "Consolas"], "monospace")

    readonly property int fsCaption: 11
    readonly property int fsSmall: 12
    readonly property int fsBody: 13
    readonly property int fsLarge: 15
    readonly property int fsTitle: 20
    readonly property int fsHeadline: 24
    readonly property int fsDisplay: 30

    // ---------- 形状 / 间距 ----------
    readonly property int radiusSmall: 6
    readonly property int radius: 8        // 控件
    readonly property int radiusLarge: 14  // 面板
    readonly property int gap: 8
    readonly property int pad: 16
    readonly property int pagePad: 28
    readonly property int controlHeight: 34

    // ---------- 基础色 ----------
    readonly property color bg:          dark ? "#0e1320" : "#eef1f7"
    readonly property color sidebar:     dark ? "#0b0f1a" : "#e6eaf2"
    readonly property color surface:     dark ? "#151b2b" : "#ffffff"
    readonly property color surfaceAlt:  dark ? "#1b2236" : "#f5f7fb"  // 输入框、嵌套区域
    readonly property color hover:       dark ? "#222a40" : "#edf0f7"
    readonly property color pressed:     dark ? "#2a3350" : "#e2e7f1"
    readonly property color line:        dark ? "#252e47" : "#dde2ed"
    readonly property color lineStrong:  dark ? "#34405f" : "#c5cddd"
    readonly property color text:        dark ? "#e6eaf4" : "#171c2b"
    readonly property color textMuted:   dark ? "#8f98b3" : "#5b6480"
    readonly property color textFaint:   dark ? "#5f6883" : "#8d95ab"
    readonly property color shadow:      dark ? "#80000000" : "#1f2a3d5c"

    // 强调色：鸢尾蓝紫，长时间看也不刺眼，与绿/琥珀/红状态色都拉得开
    readonly property color accent:      dark ? "#8a93ff" : "#4f5bd5"
    readonly property color accentHover: dark ? "#9ea5ff" : "#4350c4"
    readonly property color accentPress: dark ? "#7680f0" : "#3843ad"
    readonly property color accentSoft:  dark ? "#232a52" : "#e5e8fb"
    readonly property color onAccent:    dark ? "#0e1320" : "#ffffff"

    // ---------- 状态色 ----------
    readonly property color online:      dark ? "#3dd68c" : "#17935a"
    readonly property color amber:       dark ? "#f2b24c" : "#b7790f"
    readonly property color danger:      dark ? "#ff6b6b" : "#d03f3f"
    readonly property color idle:        dark ? "#6f7894" : "#8a93a8"
    readonly property color onlineSoft:  dark ? "#143528" : "#e1f4ea"
    readonly property color amberSoft:   dark ? "#3a2d14" : "#fbf0db"
    readonly property color dangerSoft:  dark ? "#3d1c22" : "#fbe5e5"
    readonly property color idleSoft:    dark ? "#1f2638" : "#eceff5"

    // 日志级别色
    readonly property color logDebug:    dark ? "#8f98b3" : "#69728c"
    readonly property color logTrace:    dark ? "#5f6883" : "#9aa1b4"

    // 状态分组：online / busy / wait / error / idle
    function stateKind(s) {
        switch (s) {
        case Client.Online:
        case Client.Direct: return "online"
        case Client.Starting:
        case Client.Connecting:
        case Client.Authenticating:
        case Client.Reconnecting:
        case Client.Stopping: return "busy"
        case Client.Waiting: return "wait"
        case Client.Error:
        case Client.NoLink: return "error"
        default: return "idle"
        }
    }
    function stateColor(s) {
        switch (stateKind(s)) {
        case "online": return Client.degraded ? amber : online
        case "busy": return amber
        case "wait": return accent
        case "error": return danger
        default: return idle
        }
    }
    function stateSoftColor(s) {
        switch (stateKind(s)) {
        case "online": return Client.degraded ? amberSoft : onlineSoft
        case "busy": return amberSoft
        case "wait": return accentSoft
        case "error": return dangerSoft
        default: return idleSoft
        }
    }
    function levelColor(level) {
        switch (level) {
        case 1: return danger
        case 3: return logDebug
        case 4: return logTrace
        default: return text
        }
    }
}
