import QtQuick
import QtQuick.Layouts

// 设置分组标题：图标 + 标题 + 一句说明
RowLayout {
    id: root
    property string iconName
    property string title
    property string description: ""
    spacing: 12
    Layout.fillWidth: true

    Rectangle {
        Layout.alignment: Qt.AlignTop
        implicitWidth: 32
        implicitHeight: 32
        radius: 9
        color: Theme.accentSoft
        Icon {
            anchors.centerIn: parent
            name: root.iconName
            size: 17
            color: Theme.accent
        }
    }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 1
        Text {
            text: root.title
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsLarge
            font.weight: Font.DemiBold
        }
        Text {
            Layout.fillWidth: true
            visible: root.description !== ""
            text: root.description
            color: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsSmall
            wrapMode: Text.Wrap
        }
    }
}
