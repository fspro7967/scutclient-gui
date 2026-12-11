import QtQuick
import QtQuick.Controls.impl

// 单色线条图标：icons/<name>.svg 以白色绘制，由 IconImage 按 color 着色。
// IconImage 在 CPU 上重新着色，软件渲染（离屏截图）与 RHI 下表现一致。
Item {
    id: root
    property string name
    property color color: Theme.text
    property int size: 18

    implicitWidth: size
    implicitHeight: size

    IconImage {
        anchors.fill: parent
        source: root.name !== "" ? Qt.resolvedUrl("icons/" + root.name + ".svg") : ""
        sourceSize: Qt.size(root.size * 2, root.size * 2)
        color: root.color
        smooth: true
        mipmap: true
    }
}
