import QtQuick
import QtQuick.Layouts
import QtQuick.Effects

// 面板：细边框，默认无阴影；elevated=true 时加柔和投影（只用在主视觉上）。
// 子项放进内部 ColumnLayout。
Item {
    id: root
    property bool elevated: false
    property int padding: 20
    property alias spacing: column.spacing
    property alias color: bg.color
    property alias border: bg.border
    default property alias content: column.data

    implicitHeight: column.implicitHeight + padding * 2
    implicitWidth: column.implicitWidth + padding * 2

    MultiEffect {
        visible: root.elevated
        source: bg
        anchors.fill: bg
        shadowEnabled: true
        shadowColor: Theme.dark ? "#000000" : "#2a3552"
        shadowOpacity: Theme.dark ? 0.55 : 0.16
        shadowBlur: 1.0
        blurMax: 32
        shadowVerticalOffset: 6
        paddingRect: Qt.rect(0, 0, 0, 0)
        autoPaddingEnabled: true
    }

    Rectangle {
        id: bg
        anchors.fill: parent
        radius: Theme.radiusLarge
        color: Theme.surface
        border.width: 1
        border.color: Theme.line
    }

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: root.padding
        spacing: 12
    }
}
