import QtQuick
import QtQuick.Shapes

// 小号转圈指示器
Item {
    id: root
    property color color: Theme.accent
    property real lineWidth: 2
    // 窗口隐藏到托盘或最小化时停止动画，避免后台持续 60Hz 渲染
    property bool running: visible && (root.Window.visibility !== Window.Hidden && root.Window.visibility !== Window.Minimized)
    implicitWidth: 16
    implicitHeight: 16

    Shape {
        id: shape
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.color
            strokeWidth: root.lineWidth
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            PathAngleArc {
                centerX: root.width / 2
                centerY: root.height / 2
                radiusX: root.width / 2 - root.lineWidth
                radiusY: root.height / 2 - root.lineWidth
                startAngle: 0
                sweepAngle: 270
            }
        }
        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 900
            loops: Animation.Infinite
            running: root.running
        }
    }
}
