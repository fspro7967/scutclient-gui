import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

AbstractButton {
    id: control
    property string iconName
    property bool active: false
    property string shortcutHint: ""

    implicitHeight: 40
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsLarge - 1
    font.weight: active ? Font.DemiBold : Font.Normal

    background: Rectangle {
        radius: Theme.radius
        color: control.active ? (Theme.dark ? "#1a2140" : "#ffffff")
             : control.down ? Theme.pressed
             : control.hovered ? Qt.alpha(Theme.hover, 0.8) : "transparent"
        border.width: control.active && !Theme.dark ? 1 : 0
        border.color: Theme.line
        Behavior on color { ColorAnimation { duration: 140 } }

        // 选中指示条
        Rectangle {
            width: 3
            height: control.active ? 18 : 0
            radius: 1.5
            anchors.left: parent.left
            anchors.leftMargin: -1
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.accent
            Behavior on height { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -2
            radius: parent.radius + 2
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            opacity: 0.55
            visible: control.visualFocus
        }
    }

    contentItem: RowLayout {
        spacing: 12
        Item { Layout.preferredWidth: 4 }
        Icon {
            name: control.iconName
            size: 18
            color: control.active ? Theme.accent : (control.hovered ? Theme.text : Theme.textMuted)
            Behavior on color { ColorAnimation { duration: 140 } }
        }
        Text {
            Layout.fillWidth: true
            text: control.text
            font: control.font
            color: control.active || control.hovered ? Theme.text : Theme.textMuted
            elide: Text.ElideRight
        }
        Text {
            visible: control.hovered && control.shortcutHint !== ""
            text: control.shortcutHint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsCaption
            color: Theme.textFaint
            Layout.rightMargin: 8
        }
    }
}
