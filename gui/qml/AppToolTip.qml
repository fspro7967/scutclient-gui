import QtQuick
import QtQuick.Controls.Basic

ToolTip {
    id: control
    delay: 450
    timeout: 6000
    padding: 0
    topPadding: 6
    bottomPadding: 6
    leftPadding: 10
    rightPadding: 10
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsSmall

    contentItem: Text {
        text: control.text
        font: control.font
        color: Theme.dark ? "#0e1320" : "#f2f4fa"
        wrapMode: Text.Wrap
    }
    background: Rectangle {
        radius: Theme.radiusSmall
        color: Theme.dark ? "#e6eaf4" : "#1d2335"
    }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }
}
