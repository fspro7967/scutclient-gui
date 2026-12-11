import QtQuick
import QtQuick.Layouts

// 小标签：圆点 + 文字，或图标 + 文字
Rectangle {
    id: root
    property string text
    property color tone: Theme.textMuted
    property string iconName: ""
    property bool dot: iconName === ""

    implicitHeight: 24
    implicitWidth: row.implicitWidth + 20
    radius: height / 2
    color: Qt.alpha(tone, Theme.dark ? 0.14 : 0.10)
    border.width: 1
    border.color: Qt.alpha(tone, Theme.dark ? 0.32 : 0.28)

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Rectangle {
            visible: root.dot
            implicitWidth: 6
            implicitHeight: 6
            radius: 3
            color: root.tone
        }
        Icon {
            visible: !root.dot
            name: root.iconName
            size: 13
            color: root.tone
        }
        Text {
            text: root.text
            color: root.tone
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsSmall
            font.weight: Font.Medium
        }
    }
}
