import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// kind: "primary" | "secondary" | "ghost" | "danger" | "quiet"(仅图标的工具按钮)
Button {
    id: control
    property string kind: "secondary"
    property string iconName: ""
    property bool loading: false
    property string tip: ""
    property color tint: Theme.accent  // primary 的底色，可换成状态色
    property int iconSize: 16

    readonly property bool iconOnly: text === "" && iconName !== ""

    implicitHeight: Theme.controlHeight
    implicitWidth: iconOnly ? implicitHeight
                            : Math.max(implicitHeight, contentItem.implicitWidth + leftPadding + rightPadding)
    leftPadding: iconOnly ? 0 : 14
    rightPadding: iconOnly ? 0 : 14
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fsBody
    font.weight: Font.Medium
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    property color fg: {
        if (!enabled) return Theme.textFaint
        switch (kind) {
        case "primary": return Theme.dark ? "#0e1320" : "#ffffff"
        case "danger": return Theme.danger
        case "ghost": return control.hovered ? Theme.text : Theme.textMuted
        case "quiet": return control.hovered ? Theme.text : Theme.textMuted
        default: return Theme.text
        }
    }

    contentItem: Item {
        implicitWidth: row.implicitWidth
        implicitHeight: row.implicitHeight
        RowLayout {
            id: row
            anchors.centerIn: parent
            spacing: 7
            Spinner {
                visible: control.loading
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                color: control.fg
            }
            Icon {
                visible: control.iconName !== "" && !control.loading
                name: control.iconName
                size: control.iconSize
                color: control.fg
            }
            Text {
                visible: control.text !== ""
                text: control.text
                font: control.font
                color: control.fg
                elide: Text.ElideRight
            }
        }
    }

    background: Rectangle {
        radius: Theme.radius
        color: {
            const k = control.kind
            if (k === "primary") {
                if (!control.enabled) return Theme.hover
                const c = control.tint
                return control.down ? Qt.darker(c, 1.12) : control.hovered ? Qt.lighter(c, 1.07) : c
            }
            if (k === "secondary")
                return control.down ? Theme.pressed : control.hovered ? Theme.hover : Theme.surfaceAlt
            if (k === "danger")
                return control.down ? Qt.alpha(Theme.danger, 0.22) : control.hovered ? Qt.alpha(Theme.danger, 0.14) : "transparent"
            return control.down ? Theme.pressed : control.hovered ? Theme.hover : "transparent"
        }
        border.width: control.kind === "secondary" || control.kind === "danger" ? 1 : 0
        border.color: control.kind === "danger" ? Qt.alpha(Theme.danger, 0.45) : Theme.line
        Behavior on color { ColorAnimation { duration: 120 } }

        // 键盘焦点环
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            opacity: 0.55
            visible: control.visualFocus
        }
    }

    AppToolTip {
        visible: control.tip !== "" && control.hovered
        text: control.tip
    }
}
