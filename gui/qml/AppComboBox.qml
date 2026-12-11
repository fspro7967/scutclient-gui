pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: control
    property string placeholder: ""
    property string leadingIcon: ""
    // 可选：当 currentIndex 为 -1 时显示的文本
    property string fallbackText: ""
    // 可选：左侧状态圆点颜色（透明则不显示）
    property color dotColor: "transparent"

    implicitHeight: Theme.controlHeight
    implicitWidth: 220
    leftPadding: leadingIcon !== "" || dotColor.a > 0 ? 30 : 11
    rightPadding: 32
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsBody
    hoverEnabled: true
    displayText: currentIndex < 0 ? (fallbackText !== "" ? fallbackText : placeholder) : currentText

    delegate: ItemDelegate {
        id: item
        required property int index
        required property var model
        width: ListView.view ? ListView.view.width : 200
        height: 32
        leftPadding: 10
        rightPadding: 10
        hoverEnabled: true
        highlighted: control.highlightedIndex === index
        contentItem: Row {
            spacing: 8
            Icon {
                name: "check"
                size: 14
                anchors.verticalCenter: parent.verticalCenter
                color: Theme.accent
                opacity: control.currentIndex === item.index ? 1 : 0
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: item.width - 42
                text: {
                    const m = item.model
                    if (control.textRole === "")
                        return m.modelData !== undefined ? String(m.modelData) : ""
                    return m[control.textRole] !== undefined ? String(m[control.textRole]) : ""
                }
                font: control.font
                color: control.currentIndex === item.index ? Theme.text : Theme.textMuted
                elide: Text.ElideRight
            }
        }
        background: Rectangle {
            radius: Theme.radiusSmall
            color: item.highlighted || item.hovered ? Theme.hover : "transparent"
        }
    }

    indicator: Icon {
        name: "chevron-down"
        size: 15
        x: control.width - width - 11
        y: (control.height - height) / 2
        color: control.hovered ? Theme.text : Theme.textMuted
        rotation: control.popup.visible ? 180 : 0
        Behavior on rotation { NumberAnimation { duration: 150 } }
    }

    contentItem: Text {
        text: control.displayText
        font: control.font
        color: !control.enabled ? Theme.textFaint
             : control.currentIndex < 0 && control.fallbackText === "" ? Theme.textFaint : Theme.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    Icon {
        visible: control.leadingIcon !== ""
        name: control.leadingIcon
        size: 15
        color: Theme.textFaint
        anchors.left: parent.left
        anchors.leftMargin: 11
        anchors.verticalCenter: parent.verticalCenter
    }

    Rectangle {
        visible: control.dotColor.a > 0 && control.leadingIcon === ""
        width: 8
        height: 8
        radius: 4
        color: control.dotColor
        anchors.left: parent.left
        anchors.leftMargin: 13
        anchors.verticalCenter: parent.verticalCenter
    }

    background: Rectangle {
        radius: Theme.radius
        color: control.enabled ? (control.pressed ? Theme.pressed : Theme.surfaceAlt) : Theme.bg
        border.width: control.visualFocus || control.popup.visible ? 1.5 : 1
        border.color: control.visualFocus || control.popup.visible ? Theme.accent
                    : control.hovered ? Theme.lineStrong : Theme.line
        Behavior on border.color { ColorAnimation { duration: 120 } }
    }

    popup: Popup {
        y: control.height + 4
        width: control.width
        implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, 320)
        padding: 4
        transformOrigin: Item.Top

        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 }
            NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: 140; easing.type: Easing.OutCubic }
        }
        exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
        }

        background: Rectangle {
            radius: Theme.radius + 2
            color: Theme.surface
            border.width: 1
            border.color: Theme.lineStrong
            Rectangle {
                z: -1
                anchors.fill: parent
                anchors.topMargin: 4
                anchors.margins: -1
                radius: parent.radius + 1
                color: Theme.shadow
                opacity: 0.35
            }
        }
    }
}
