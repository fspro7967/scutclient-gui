import QtQuick
import QtQuick.Layouts

// 表单行：左侧标签（可带说明），右侧控件
RowLayout {
    id: root
    property string label
    property string hint: ""
    property int labelWidth: 168
    default property alias field: slot.data
    Layout.fillWidth: true
    spacing: 16

    ColumnLayout {
        Layout.preferredWidth: root.labelWidth
        Layout.maximumWidth: root.labelWidth
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: 8
        spacing: 2
        Text {
            Layout.fillWidth: true
            text: root.label
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsBody
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            visible: root.hint !== ""
            text: root.hint
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fsCaption
            wrapMode: Text.Wrap
        }
    }
    RowLayout {
        id: slot
        Layout.fillWidth: true
        Layout.alignment: Qt.AlignTop
        spacing: 8
    }
}
