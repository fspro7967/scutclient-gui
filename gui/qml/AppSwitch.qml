import QtQuick
import QtQuick.Controls.Basic

Switch {
    id: control
    hoverEnabled: true
    padding: 0
    spacing: 10
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsBody
    implicitWidth: text !== "" ? contentItem.implicitWidth : indicator.implicitWidth
    implicitHeight: Math.max(indicator.implicitHeight, contentItem.implicitHeight)

    indicator: Rectangle {
        implicitWidth: 38
        implicitHeight: 22
        x: control.text !== "" ? control.width - width : 0
        y: (control.height - height) / 2
        radius: height / 2
        color: control.checked ? (control.enabled ? Theme.accent : Theme.lineStrong)
                               : (control.hovered ? Theme.lineStrong : Theme.line)
        Behavior on color { ColorAnimation { duration: 140 } }

        Rectangle {
            width: 16
            height: 16
            radius: 8
            y: 3
            x: control.checked ? parent.width - width - 3 : 3
            color: control.checked ? (Theme.dark ? "#0e1320" : "#ffffff") : (Theme.dark ? "#c7cde0" : "#ffffff")
            Behavior on x { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: height / 2
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            opacity: 0.55
            visible: control.visualFocus
        }
    }

    contentItem: Text {
        text: control.text
        font: control.font
        color: control.enabled ? Theme.text : Theme.textFaint
        verticalAlignment: Text.AlignVCenter
        rightPadding: control.text !== "" ? control.indicator.width + control.spacing : 0
    }
}
