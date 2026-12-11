import QtQuick
import QtQuick.Layouts

// 一行日志（概览预览与日志页共用）
Item {
    id: root
    // 与 LogModel 的角色同名，作为 ListView 委托时自动注入
    required property string time
    required property string category
    required property int level
    required property string message
    property bool wrap: false
    property bool hovered: false

    implicitHeight: Math.max(24, msg.implicitHeight + 8)

    Rectangle {
        anchors.fill: parent
        radius: Theme.radiusSmall
        color: root.level === 1 ? Qt.alpha(Theme.danger, Theme.dark ? 0.08 : 0.05)
             : root.hovered ? Theme.hover : "transparent"
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        spacing: 10

        Text {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 4
            text: root.time
            color: Theme.textFaint
            font.family: Theme.monoFamily
            font.pixelSize: Theme.fsSmall
            font.features: { "tnum": 1 }
        }
        Rectangle {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 4
            Layout.preferredWidth: 48
            Layout.preferredHeight: 16
            radius: 4
            readonly property color tone: root.category === "8021X" ? Theme.accent
                                        : root.category === "DRCOM" ? Theme.online
                                        : root.category === "GUI" ? Theme.amber
                                        : root.category === "RAW" ? Theme.danger : Theme.textMuted
            color: Qt.alpha(tone, Theme.dark ? 0.14 : 0.10)
            Text {
                anchors.centerIn: parent
                text: root.category === "8021X" ? "802.1X" : root.category
                color: parent.tone
                font.family: Theme.monoFamily
                font.pixelSize: 10
                font.weight: Font.Medium
            }
        }
        Text {
            id: msg
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 4
            text: root.message
            color: Theme.levelColor(root.level)
            font.family: Theme.monoFamily
            font.pixelSize: Theme.fsSmall
            wrapMode: root.wrap ? Text.Wrap : Text.NoWrap
            elide: root.wrap ? Text.ElideNone : Text.ElideRight
            textFormat: Text.PlainText
        }
    }
}
