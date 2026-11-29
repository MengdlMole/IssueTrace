pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Dialog {
    id: root
    required property var controller
    required property var typeOptions
    property string issueId: ""
    property string issueTitle: ""
    property bool screenshot: false
    property string errorText: ""
    readonly property bool busy: controller.materialJobActive
    signal imported

    Connections {
        target: root.controller
        function onMaterialJobFinished(importing, error) {
            if (!importing || !root.visible) return
            root.errorText = error
            if (!error.length) {
                root.imported()
                root.close()
            }
        }
    }

    function begin(issue, type, draft, urls, captureImage) {
        issueId = issue.id
        issueTitle = issue.title
        materials.clear()
        recordBody.text = draft
        recordType.currentIndex = Math.max(0, recordType.indexOfValue(type))
        screenshot = false
        errorText = ""
        addFiles(urls)
        if (captureImage) addScreenshot()
        open()
    }

    function addFiles(urls) {
        for (const url of urls) {
            const key = String(url)
            let found = false
            for (let i = 0; i < materials.count; ++i)
                if (materials.get(i).url === key) found = true
            if (!found) {
                const file = controller.materialFile(url)
                materials.append({url: key, name: file.name || "未知文件", bytes: file.bytes})
            }
        }
    }

    function addScreenshot() {
        if (controller.captureMaterialScreenshot()) {
            screenshot = true
            errorText = ""
        } else {
            errorText = "剪贴板没有可导入的图片，或图片超过 100 MB。"
        }
    }

    function submit() {
        const files = []
        for (let i = 0; i < materials.count; ++i) files.push(materials.get(i).url)
        errorText = controller.importMaterials(issueId, recordType.currentValue,
                                               recordBody.text, files, screenshot)
    }

    objectName: "materialImportDialog"
    title: "导入材料"
    modal: true
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(620, (Overlay.overlay ? Overlay.overlay.width : 650) - 32)
    height: Math.min(520, (Overlay.overlay ? Overlay.overlay.height : 560) - 32)
    onOpened: recordBody.forceActiveFocus()
    onClosed: controller.clearMaterialScreenshot()
    padding: 20

    ListModel { id: materials }

    contentItem: ColumnLayout {
        spacing: 10
        enabled: !root.busy
        Label {
            Layout.fillWidth: true
            text: "保存到 · " + root.issueTitle
            elide: Text.ElideRight
            font.bold: true
        }
        RowLayout {
            spacing: 8
            Label { text: "记录类型" }
            ComboBox {
                id: recordType
                Layout.preferredWidth: 136
                Accessible.name: "记录类型"
                model: root.typeOptions
                textRole: "label"
                valueRole: "value"
            }
        }
        Label { text: "材料说明" }
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 86
            TextArea {
                id: recordBody
                objectName: "materialImportBody"
                Accessible.name: "材料说明"
                placeholderText: "例如：复现环境和排查结果"
                wrapMode: TextEdit.Wrap
                selectByMouse: true
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Button { text: "添加文件…"; onClicked: picker.open() }
            Button { text: "添加剪贴板截图"; onClicked: root.addScreenshot() }
            Item { Layout.fillWidth: true }
            Label { text: (materials.count + (root.screenshot ? 1 : 0)) + " 项 · 每批最多 100 MB" }
        }
        RowLayout {
            visible: root.screenshot
            Label { text: "剪贴板截图.png"; Layout.fillWidth: true }
            Button {
                text: "移除截图"
                onClicked: {
                    root.screenshot = false
                    root.controller.clearMaterialScreenshot()
                }
            }
        }
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 48
            clip: true
            model: materials
            ScrollBar.vertical: ScrollBar {}
            delegate: RowLayout {
                id: row
                required property int index
                required property string name
                required property real bytes
                width: ListView.view ? ListView.view.width - 14 : 0
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: row.name
                    elide: Text.ElideMiddle
                }
                Label {
                    text: row.bytes < 0 ? "不可读取"
                        : Math.ceil(row.bytes / 1024) + " KB"
                }
                Button {
                    text: "移除"
                    Accessible.name: "移除 " + row.name
                    onClicked: materials.remove(row.index)
                }
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.minimumHeight: 20
            wrapMode: Text.Wrap
            text: root.busy ? "正在导入材料…" : root.errorText
        }
    }

    footer: DialogButtonBox {
        Button { text: "取消"; enabled: !root.busy; onClicked: root.reject() }
        Button {
            objectName: "submitMaterialsButton"
            text: "导入"
            highlighted: true
            enabled: !root.busy &&
                (root.screenshot || materials.count > 0 || recordBody.text.trim().length > 0)
            onClicked: root.submit()
        }
    }
    FileDialog {
        id: picker
        title: "选择材料文件"
        fileMode: FileDialog.OpenFiles
        onAccepted: root.addFiles(selectedFiles)
    }
}
