import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Frame {
    id: root
    required property var controller
    required property var typeOptions
    property string loadedIssueId: ""
    property bool restoring: false
    signal entryAdded()

    function optionIndex(value) {
        for (let i = 0; i < typeOptions.length; ++i)
            if (typeOptions[i].value === value) return i
        return 0
    }
    function saveDraft() {
        draftSaveTimer.stop()
        const issueId = controller.selectedIssue.id
        if (issueId && loadedIssueId === issueId)
            controller.saveTimelineDraft(issueId, timelineType.currentValue, timelineInput.text)
    }
    function reloadDraft() {
        const issueId = controller.selectedIssue.id || ""
        if (loadedIssueId === issueId) return
        draftSaveTimer.stop()
        restoring = true
        loadedIssueId = issueId
        const draft = controller.loadTimelineDraft(issueId)
        timelineInput.text = draft.content || ""
        timelineType.currentIndex = optionIndex(draft.type || "note")
        restoring = false
    }
    function submit(asProgress) {
        if (!timelineInput.text.trim()) return
        const type = asProgress ? "progress" : timelineType.currentValue
        if (controller.addTimelineEntry(type, timelineInput.text)) {
            timelineInput.clear()
            entryAdded()
            draftSaveTimer.stop()
            controller.saveTimelineDraft(controller.selectedIssue.id, type, "")
            timelineInput.forceActiveFocus()
        }
    }
    function focusProgress() {
        reloadDraft()
        if (!timelineInput.text.trim()) timelineType.currentIndex = optionIndex("progress")
        timelineInput.forceActiveFocus()
        timelineInput.cursorPosition = timelineInput.length
    }
    function forceInputFocus() { timelineInput.forceActiveFocus() }
    function openImport(files, captureImage) {
        if (controller.selectedIssue.id)
            materialImport.begin(controller.selectedIssue, timelineType.currentValue,
                                 timelineInput.text, files, captureImage)
    }

    Layout.fillWidth: true

    ColumnLayout {
        anchors.fill: parent
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 120
            ScrollBar.vertical.policy: ScrollBar.AsNeeded
            TextArea {
                id: timelineInput
                objectName: "timelineComposerInput"
                wrapMode: TextEdit.Wrap
                placeholderTextColor: Qt.alpha(palette.text, 0.7)
                placeholderText: "随手记下发现、进展或下一步；可粘贴截图、拖入日志和附件"
                onTextChanged: if (!root.restoring) draftSaveTimer.restart()
                Keys.onPressed: function(event) {
                    if ((event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)) &&
                            (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                        root.submit((event.modifiers & Qt.ShiftModifier) !== 0)
                        event.accepted = true
                    } else if (event.matches(StandardKey.Paste) && controller.clipboardHasImage()) {
                        root.openImport([], true)
                        event.accepted = true
                    }
                }
                DropArea {
                    anchors.fill: parent
                    onDropped: function(drop) {
                        if (drop.hasUrls) root.openImport(drop.urls, false)
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ComboBox {
                id: timelineType
                Layout.preferredWidth: 110
                model: root.typeOptions
                textRole: "label"
                valueRole: "value"
                onActivated: draftSaveTimer.restart()
            }
            Label {
                Layout.fillWidth: true
                text: "草稿自动保存 · Ctrl/⌘+Enter 记录"
                color: palette.mid
                font.pixelSize: 11
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideLeft
            }
        }
        Flow {
            Layout.fillWidth: true
            Layout.preferredHeight: childrenRect.height
            spacing: 6
            QuietButton {
                objectName: "openMaterialImportButton"
                text: "导入材料…"
                onClicked: root.openImport([], false)
            }
            QuietButton {
                text: "记录进展"
                enabled: timelineInput.text.trim().length > 0
                onClicked: root.submit(true)
            }
            Button {
                text: "记录"
                highlighted: true
                enabled: timelineInput.text.trim().length > 0
                onClicked: root.submit(false)
            }
        }
    }

    Timer { id: draftSaveTimer; interval: 500; onTriggered: root.saveDraft() }
    Component.onCompleted: reloadDraft()
    Connections {
        target: root.controller
        function onSelectedIssueChanged() { root.reloadDraft() }
    }
    MaterialImportDialog {
        id: materialImport
        controller: root.controller
        typeOptions: root.typeOptions
        onImported: {
            timelineInput.clear()
            root.saveDraft()
            root.entryAdded()
        }
    }
}
