pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// options: [{ value, text, icon }]
Rectangle {
    id: root
    property var options: []
    property string value: ""
    signal activated(string value)

    implicitHeight: Theme.controlHeight
    implicitWidth: row.implicitWidth + 6
    radius: Theme.radius
    color: Theme.surfaceAlt
    border.width: 1
    border.color: Theme.line

    readonly property int currentIndex: {
        for (let i = 0; i < options.length; ++i)
            if (options[i].value === value) return i
        return -1
    }

    // 滑动的选中块
    Rectangle {
        id: thumb
        visible: root.currentIndex >= 0 && rep.count > 0
        readonly property Item target: root.currentIndex >= 0 && rep.count > root.currentIndex ? rep.itemAt(root.currentIndex) : null
        x: target ? row.x + target.x : 3
        y: 3
        width: target ? target.width : 0
        height: root.height - 6
        radius: Theme.radius - 2
        color: Theme.dark ? Theme.pressed : "#ffffff"
        border.width: Theme.dark ? 0 : 1
        border.color: Theme.line
        Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        Behavior on width { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
    }

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 0
        Repeater {
            id: rep
            model: root.options
            delegate: AbstractButton {
                id: seg
                required property var modelData
                required property int index
                readonly property bool selected: root.currentIndex === index
                implicitHeight: root.height - 6
                implicitWidth: segRow.implicitWidth + 24
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                onClicked: root.activated(modelData.value)
                contentItem: Item {
                    RowLayout {
                        id: segRow
                        anchors.centerIn: parent
                        spacing: 6
                        Icon {
                            visible: !!seg.modelData.icon
                            name: seg.modelData.icon ? seg.modelData.icon : ""
                            size: 14
                            color: seg.selected ? Theme.accent : Theme.textMuted
                        }
                        Text {
                            text: seg.modelData.text
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fsBody
                            font.weight: seg.selected ? Font.Medium : Font.Normal
                            color: seg.selected || seg.hovered ? Theme.text : Theme.textMuted
                        }
                    }
                }
                background: Rectangle {
                    radius: Theme.radius - 2
                    color: "transparent"
                    border.width: seg.visualFocus ? 2 : 0
                    border.color: Theme.accent
                }
            }
        }
    }
}
