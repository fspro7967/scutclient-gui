import QtQuick
import QtQuick.Layouts

// 页面标题行：标题 + 副标题，右侧可放附加控件
RowLayout {
    id: root
    property string title
    property string subtitle: ""
    default property alias extra: slot.data
    Layout.fillWidth: true
    spacing: 12

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 3
        Text {
            text: root.title
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsTitle + 2
            font.weight: Font.Bold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            visible: root.subtitle !== ""
            text: root.subtitle
            color: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsBody
            elide: Text.ElideRight
        }
    }
    RowLayout {
        id: slot
        Layout.alignment: Qt.AlignVCenter
        spacing: 8
    }
}
