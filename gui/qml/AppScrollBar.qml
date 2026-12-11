import QtQuick
import QtQuick.Controls.Basic

ScrollBar {
    id: control
    minimumSize: 0.08
    padding: 3
    contentItem: Rectangle {
        implicitWidth: control.interactive ? 6 : 3
        implicitHeight: control.interactive ? 6 : 3
        radius: width / 2
        color: control.pressed ? Theme.textMuted : Theme.lineStrong
        opacity: control.policy === ScrollBar.AlwaysOn || (control.active && control.size < 1.0) ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
    }
    background: Item {}
}
