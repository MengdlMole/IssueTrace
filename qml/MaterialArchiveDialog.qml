pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Dialog {
    id: root
    required property var controller
    property string issueId: ""
    property string errorText: ""
    property int selectedCount: 0
    readonly property bool busy: controller.materialJobActive

    Connections {
        target: root.controller
        function onMaterialJobFinished(importing, error) {
            if (importing || !root.visible) return
            root.errorText = error
            if (!error.length) root.close()
        }
    }

    function begin() {
        issueId = controller.selectedIssue.id
        errorText = ""
        entries.clear()
        for (const entry of controller.timeline) {
            entries.append({entryId: entry.id, time: entry.occurredAt,
                            preview: entry.content.replace(/\s+/g, " "), included: true})
        }
        selectedCount = entries.count
        open()
    }

    function setAll(value) {
        for (let i = 0; i < entries.count; ++i) entries.setProperty(i, "included", value)
        selectedCount = value ? entries.count : 0
    }

    function save(destination) {
        const ids = []
        for (let i = 0; i < entries.count; ++i)
            if (entries.get(i).included) ids.push(entries.get(i).entryId)
        errorText = controller.archiveLocalIssue(issueId, destination, ids)
    }

    title: "归档材料"
    modal: true
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(620, (Overlay.overlay ? Overlay.overlay.width : 650) - 32)
    height: Math.min(480, (Overlay.overlay ? Overlay.overlay.height : 510) - 32)
    padding: 20

    ListModel { id: entries }

    contentItem: ColumnLayout {
        spacing: 10
        Label {
            text: "选择要归档的时间线记录"
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            text: "事件描述、结论及描述图片会包含在归档中。每次生成一个新的本地目录。"
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            enabled: !root.busy
            spacing: 8
            Button { text: "全选"; enabled: entries.count > 0; onClicked: root.setAll(true) }
            Button { text: "清空选择"; enabled: root.selectedCount > 0; onClicked: root.setAll(false) }
            Item { Layout.fillWidth: true }
            Label { text: "已选 " + root.selectedCount + " / " + entries.count }
        }
        ListView {
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            enabled: !root.busy
            model: entries
            ScrollBar.vertical: ScrollBar {}
            delegate: CheckDelegate {
                id: row
                required property int index
                required property bool included
                required property string time
                required property string preview
                width: ListView.view ? ListView.view.width - 14 : 0
                text: row.time + " · " + row.preview
                checked: row.included
                onToggled: {
                    entries.setProperty(row.index, "included", checked)
                    root.selectedCount += checked ? 1 : -1
                }
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.minimumHeight: 20
            text: root.busy ? "正在归档材料…" : root.errorText
            wrapMode: Text.Wrap
        }
    }
    footer: DialogButtonBox {
        Button { text: "取消"; enabled: !root.busy; onClicked: root.reject() }
        Button {
            text: root.selectedCount === 0 ? "仅归档事件概要…" : "选择归档位置…"
            highlighted: true
            enabled: !root.busy
            onClicked: folder.open()
        }
    }
    FolderDialog {
        id: folder
        title: "选择本地归档位置"
        onAccepted: root.save(selectedFolder)
    }
}
