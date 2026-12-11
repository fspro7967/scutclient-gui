import QtQuick
import QtQuick.Layouts

// 提示条：tone 决定颜色（Theme.danger / Theme.amber / Theme.accent）。actionText 非空时显示按钮。
Rectangle {
    id: root
    property color tone: Theme.danger
    property string iconName: "alert"
    property string title
    property string body: ""
    property string actionText: ""
    property string actionIcon: ""
    property bool actionLoading: false
    signal action()

    implicitHeight: row.implicitHeight + 24
    radius: Theme.radius + 2
    color: Qt.alpha(tone, Theme.dark ? 0.10 : 0.07)
    border.width: 1
    border.color: Qt.alpha(tone, Theme.dark ? 0.35 : 0.30)

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 14
        anchors.rightMargin: 12
        spacing: 12

        Icon {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 1
            name: root.iconName
            size: 18
            color: root.tone
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: root.title
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsBody
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: root.body !== ""
                text: root.body
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
        }
        AppButton {
            visible: root.actionText !== ""
            text: root.actionText
            iconName: root.actionIcon
            loading: root.actionLoading
            kind: "secondary"
            onClicked: root.action()
        }
    }
}
