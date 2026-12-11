pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import ScutClient

Item {
    id: page

    property bool autoScroll: true
    property bool clearArmed: false
    property string flash: ""

    function showFlash(msg) {
        flash = msg
        flashTimer.restart()
    }

    Timer { id: flashTimer; interval: 2600; onTriggered: page.flash = "" }
    Timer { id: disarmTimer; interval: 3000; onTriggered: page.clearArmed = false }

    // 复制到剪贴板（QML 没有直接的剪贴板 API）
    TextEdit { id: clip; visible: false; textFormat: TextEdit.PlainText }
    function copyAll() {
        clip.text = LogModel.allText()
        clip.selectAll()
        clip.copy()
        clip.text = ""
        showFlash("已复制 " + LogModel.count + " 条日志")
    }

    FileDialog {
        id: exportDialog
        title: "导出日志"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        nameFilters: ["日志文件 (*.log *.txt)", "所有文件 (*)"]
        onAccepted: page.showFlash(LogModel.exportTo(selectedFile) ? "已导出日志" : "导出失败：无法写入该文件")
    }

    Connections {
        target: LogModel
        function onEntryAppended() {
            if (page.autoScroll)
                Qt.callLater(list.positionViewAtEnd)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.pagePad
        spacing: 14

        PageHeader {
            title: "日志"
            subtitle: LogModel.count === LogModel.totalCount ? "共 " + LogModel.totalCount + " 条"
                                                             : "显示 " + LogModel.count + " 条，共 " + LogModel.totalCount + " 条"
            Text {
                visible: page.flash !== ""
                text: page.flash
                color: Theme.online
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fsSmall
                Layout.rightMargin: 4
            }
            AppButton {
                iconName: "copy"
                tip: "复制当前显示的日志"
                enabled: LogModel.count > 0
                onClicked: page.copyAll()
            }
            AppButton {
                iconName: "export"
                tip: "导出到文件"
                enabled: LogModel.totalCount > 0
                onClicked: exportDialog.open()
            }
            AppButton {
                kind: page.clearArmed ? "danger" : "secondary"
                iconName: "trash"
                text: page.clearArmed ? "确认清空" : ""
                tip: page.clearArmed ? "" : "清空日志"
                enabled: LogModel.totalCount > 0
                onClicked: {
                    if (page.clearArmed) {
                        LogModel.clear()
                        page.clearArmed = false
                    } else {
                        page.clearArmed = true
                        disarmTimer.restart()
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            AppComboBox {
                Layout.preferredWidth: 150
                model: ["只看错误", "信息及以上", "调试及以上", "全部级别"]
                currentIndex: Math.max(0, Math.min(3, LogModel.minLevel - 1))
                onActivated: (i) => LogModel.minLevel = i + 1
            }
            AppTextField {
                Layout.fillWidth: true
                Layout.maximumWidth: 360
                leadingIcon: "search"
                placeholderText: "搜索日志内容"
                text: LogModel.filterText
                onTextEdited: LogModel.filterText = text
                actionIcon: text !== "" ? "close" : ""
                actionTip: "清除搜索"
                onActionClicked: LogModel.filterText = ""
            }
            Item { Layout.fillWidth: true }
            AppSwitch {
                text: "自动滚动"
                checked: page.autoScroll
                onToggled: {
                    page.autoScroll = checked
                    if (checked)
                        list.positionViewAtEnd()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusLarge
            color: Theme.dark ? "#10162400" : Theme.surface
            border.width: 1
            border.color: Theme.line

            Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                radius: Theme.radiusLarge - 1
                color: Theme.dark ? "#111727" : Theme.surface
            }

            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: 8
                anchors.rightMargin: 4
                clip: true
                model: LogModel
                reuseItems: true
                cacheBuffer: 400
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar { id: vbar }
                delegate: LogLine {
                    id: line
                    width: ListView.view.width - 10
                    wrap: true
                    hovered: hover.hovered
                    HoverHandler { id: hover }
                }
                Component.onCompleted: positionViewAtEnd()
                onMovementEnded: page.autoScroll = atYEnd
            }

            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 340)
                visible: LogModel.count === 0
                spacing: 10
                Icon {
                    Layout.alignment: Qt.AlignHCenter
                    name: LogModel.totalCount > 0 ? "search" : "logs"
                    size: 30
                    color: Theme.textFaint
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: LogModel.totalCount > 0 ? "没有符合条件的日志" : "还没有日志"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsLarge
                    font.weight: Font.Medium
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: LogModel.totalCount > 0 ? "换个关键词，或放宽级别筛选。"
                                                  : "连接后，认证程序的每一步输出都会实时显示在这里。"
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fsBody
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}
