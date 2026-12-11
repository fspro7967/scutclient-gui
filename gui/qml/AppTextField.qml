import QtQuick
import QtQuick.Controls.Basic

// 可选：leadingIcon（左侧图标）、actionIcon（右侧图标按钮，点击发出 actionClicked）、mono（等宽）
TextField {
    id: control
    property string leadingIcon: ""
    property string actionIcon: ""
    property string actionTip: ""
    property bool mono: false
    property bool invalid: false
    signal actionClicked()

    implicitHeight: Theme.controlHeight
    implicitWidth: 220
    leftPadding: leadingIcon !== "" ? 34 : 11
    rightPadding: actionIcon !== "" ? 36 : 11
    verticalAlignment: TextInput.AlignVCenter
    font.family: mono ? Theme.monoFamily : Theme.fontFamily
    font.pixelSize: mono ? Theme.fsSmall + 0.5 : Theme.fsBody
    color: enabled ? Theme.text : Theme.textFaint
    placeholderTextColor: Theme.textFaint
    selectionColor: Qt.alpha(Theme.accent, 0.35)
    selectedTextColor: Theme.text
    selectByMouse: true
    hoverEnabled: true

    background: Rectangle {
        radius: Theme.radius
        color: control.enabled ? Theme.surfaceAlt : Theme.bg
        border.width: control.activeFocus ? 1.5 : 1
        border.color: control.invalid ? Theme.danger
                    : control.activeFocus ? Theme.accent
                    : control.hovered ? Theme.lineStrong : Theme.line
        Behavior on border.color { ColorAnimation { duration: 120 } }
    }

    Icon {
        visible: control.leadingIcon !== ""
        name: control.leadingIcon
        size: 15
        color: control.activeFocus ? Theme.accent : Theme.textFaint
        anchors.left: parent.left
        anchors.leftMargin: 11
        anchors.verticalCenter: parent.verticalCenter
    }

    AppButton {
        visible: control.actionIcon !== ""
        kind: "quiet"
        iconName: control.actionIcon
        iconSize: 15
        tip: control.actionTip
        focusPolicy: Qt.NoFocus
        width: control.height - 8
        height: control.height - 8
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        onClicked: control.actionClicked()
    }
}
