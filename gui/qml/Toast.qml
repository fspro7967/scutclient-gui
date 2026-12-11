import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// 右下角的短暂通知
Rectangle {
    id: root
    property string title
    property string body

    function show(t, b) {
        title = t
        body = b
        hideTimer.restart()
        state = "shown"
    }

    parent: Overlay.overlay
    z: 1000
    width: Math.min(360, col.implicitWidth + 64)
    height: col.implicitHeight + 24
    x: parent ? parent.width - width - 20 : 0
    y: parent ? parent.height - height - 20 : 0
    radius: Theme.radius + 2
    color: Theme.dark ? "#e6eaf4" : "#1d2335"
    opacity: 0
    visible: opacity > 0

    states: State {
        name: "shown"
        PropertyChanges { root.opacity: 1; shift.y: 0 }
    }
    transitions: Transition {
        NumberAnimation { properties: "opacity,y"; duration: 220; easing.type: Easing.OutCubic }
    }
    transform: Translate { id: shift; y: 12 }

    Timer {
        id: hideTimer
        interval: 4500
        onTriggered: root.state = ""
    }

    RowLayout {
        id: col
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 10
        Icon {
            Layout.alignment: Qt.AlignTop
            name: "pulse"
            size: 16
            color: Theme.dark ? "#4f5bd5" : "#8a93ff"
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: 300
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: root.title
                color: Theme.dark ? "#0e1320" : "#f2f4fa"
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsBody
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: root.body !== ""
                text: root.body
                color: Theme.dark ? "#4a5270" : "#b9bfd2"
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
                wrapMode: Text.Wrap
            }
        }
    }
}
