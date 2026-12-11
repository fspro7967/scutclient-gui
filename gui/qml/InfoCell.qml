import QtQuick
import QtQuick.Layouts

// 数据条中的一格：图标+名称 / 数值 / 补充说明。分隔线由所在网格决定是否绘制。
Item {
    id: root
    property string iconName
    property string label
    property string value
    property string sub: ""
    property bool mono: true
    property color valueColor: Theme.text
    property bool dividerRight: false
    property bool dividerBottom: false
    property bool firstColumn: false
    property bool lastColumn: false

    implicitHeight: col.implicitHeight + 30
    implicitWidth: 150

    ColumnLayout {
        id: col
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 18
        anchors.rightMargin: 14
        spacing: 5

        RowLayout {
            spacing: 6
            Icon { name: root.iconName; size: 14; color: Theme.textFaint }
            Text {
                Layout.fillWidth: true
                text: root.label
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
                elide: Text.ElideRight
            }
        }
        Text {
            Layout.fillWidth: true
            text: root.value !== "" ? root.value : "—"
            color: root.value !== "" ? root.valueColor : Theme.textFaint
            font.family: root.mono ? Theme.monoFamily : Theme.fontFamily
            font.pixelSize: root.mono ? Theme.fsBody + 1 : Theme.fsLarge
            font.weight: Font.Medium
            font.features: { "tnum": 1 }
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            visible: root.sub !== ""
            text: root.sub
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsCaption
            elide: Text.ElideRight
        }
    }

    Rectangle {
        visible: root.dividerRight
        width: 1
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 12
        anchors.bottomMargin: 12
        color: Theme.line
    }
    Rectangle {
        visible: root.dividerBottom
        height: 1
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: root.firstColumn ? 16 : 0
        anchors.rightMargin: root.lastColumn ? 16 : 0
        color: Theme.line
    }
}
