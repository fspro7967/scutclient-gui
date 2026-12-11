pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import ScutClient

// 刻度状态环：60 个刻度
//  在线：刻度随在线秒数逐格点亮（每分钟一圈），背后呼吸光，每次心跳向外扩散一道波纹
//  连接中：一段彗尾在刻度上旋转
//  等待时段：强调色，缓慢呼吸
//  出错：红色刻度，静止
//  离线：灰色刻度
Item {
    id: root
    property int size: 228
    readonly property int state_: Client.state
    readonly property string kind: Theme.stateKind(state_)
    property color tone: Theme.stateColor(state_)
    Behavior on tone { ColorAnimation { duration: 400 } }

    readonly property int second: Client.onlineSeconds % 60
    readonly property real radius: size / 2 - 4

    implicitWidth: size
    implicitHeight: size

    // 彗尾位置（连接中）
    property real sweep: 0
    NumberAnimation on sweep {
        from: 0
        to: 60
        duration: 1600
        loops: Animation.Infinite
        running: root.kind === "busy" && root.visible && (root.Window.visibility !== Window.Hidden && root.Window.visibility !== Window.Minimized)
    }

    // 呼吸光
    property real breath: 0.5
    SequentialAnimation on breath {
        running: (root.kind === "online" || root.kind === "wait") && root.visible && (root.Window.visibility !== Window.Hidden && root.Window.visibility !== Window.Minimized)
        loops: Animation.Infinite
        NumberAnimation { from: 0.35; to: 1.0; duration: 1700; easing.type: Easing.InOutSine }
        NumberAnimation { from: 1.0; to: 0.35; duration: 1700; easing.type: Easing.InOutSine }
    }

    Shape {
        id: glow
        anchors.fill: parent
        opacity: root.kind === "online" ? 0.55 * root.breath
               : root.kind === "wait" ? 0.30 * root.breath
               : root.kind === "error" ? 0.30 : root.kind === "busy" ? 0.22 : 0.0
        Behavior on opacity { NumberAnimation { duration: 300 } }
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: "transparent"
            fillGradient: RadialGradient {
                centerX: root.size / 2
                centerY: root.size / 2
                centerRadius: root.size / 2
                focalX: centerX
                focalY: centerY
                GradientStop { position: 0.0; color: Qt.alpha(root.tone, 0.0) }
                GradientStop { position: 0.55; color: Qt.alpha(root.tone, 0.10) }
                GradientStop { position: 0.80; color: Qt.alpha(root.tone, 0.28) }
                GradientStop { position: 1.0; color: Qt.alpha(root.tone, 0.0) }
            }
            PathAngleArc {
                centerX: root.size / 2
                centerY: root.size / 2
                radiusX: root.size / 2
                radiusY: root.size / 2
                startAngle: 0
                sweepAngle: 360
            }
        }
    }

    // 内圈细线
    Rectangle {
        anchors.centerIn: parent
        width: root.size - 58
        height: width
        radius: width / 2
        color: Theme.dark ? Qt.alpha(Theme.bg, 0.55) : Qt.alpha(Theme.surfaceAlt, 0.9)
        border.width: 1
        border.color: Theme.line
    }

    // 心跳波纹
    Rectangle {
        id: ripple
        anchors.centerIn: parent
        width: root.size - 58
        height: width
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: Theme.online
        opacity: 0
    }
    ParallelAnimation {
        id: rippleAnim
        NumberAnimation { target: ripple; property: "width"; from: root.size - 58; to: root.size - 6; duration: 1100; easing.type: Easing.OutCubic }
        NumberAnimation { target: ripple; property: "opacity"; from: 0.8; to: 0; duration: 1100; easing.type: Easing.OutQuad }
    }
    Connections {
        target: Client
        function onHeartbeatCountChanged() {
            if (root.kind === "online" && Client.heartbeatCount > 0)
                rippleAnim.restart()
        }
    }

    Repeater {
        model: 60
        delegate: Item {
            id: tick
            required property int index
            readonly property bool major: index % 5 === 0
            width: root.size
            height: root.size
            rotation: index * 6

            readonly property real level: {
                switch (root.kind) {
                case "online":
                    if (tick.index === root.second) return 1.0
                    return tick.index < root.second ? 0.85 : 0.2
                case "busy": {
                    const d = (root.sweep - tick.index + 60) % 60
                    return Math.max(0.14, 1.0 - d / 16)
                }
                case "wait": return 0.25 + 0.35 * root.breath
                case "error": return tick.major ? 0.9 : 0.55
                default: return tick.major ? 0.55 : 0.32
                }
            }
            readonly property bool head: root.kind === "online" && tick.index === root.second

            Rectangle {
                x: (root.size - width) / 2
                y: root.size / 2 - root.radius
                width: tick.head ? 4 : tick.major ? 3.5 : 2.5
                height: tick.head ? 20 : tick.major ? 15 : 11
                radius: width / 2
                antialiasing: true
                color: root.kind === "idle" ? Theme.idle : root.tone
                opacity: tick.level
            }
        }
    }

    // 中心
    Column {
        anchors.centerIn: parent
        spacing: 4
        width: root.size - 80

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: Client.stateText
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsHeadline
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            visible: text !== ""
            text: {
                switch (root.kind) {
                case "online": return Client.formatDuration(Client.onlineSeconds)
                case "wait": return Client.waitUntil !== "" ? Client.waitUntil + " 重试" : ""
                case "busy": return Client.retryCount > 0 ? "第 " + Client.retryCount + " 次重试" : ""
                default: return ""
                }
            }
            color: root.kind === "online" ? root.tone : Theme.textMuted
            font.family: root.kind === "online" ? Theme.monoFamily : Theme.fontFamily
            font.pixelSize: root.kind === "online" ? Theme.fsLarge + 1 : Theme.fsSmall
            font.weight: Font.Medium
            font.features: { "tnum": 1 }
        }
    }
}
