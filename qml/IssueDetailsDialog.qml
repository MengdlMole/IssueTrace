import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Dialog {
    id: root
    objectName: "eventDetailsDialog"
    required property var controller
    property var draftIssue: ({})
    property bool dirty: false
    property bool saving: false
    property var changes: ({})
    property bool loadingForm: false
    property bool restored: false
    property bool loadFailed: false
    readonly property bool conflict: dirty && draftIssue.formToken !== controller.selectedIssue.formToken
    readonly property int fieldLabelHeight: 22
    readonly property int fieldControlHeight: 40

    function setDraftField(id, value) {
        if (loadingForm || saving || loadFailed || !opened || !draftIssue.id || draftIssue.id !== controller.selectedIssue.id) return
        // Editors own their live text. Replacing the snapshot on every keystroke
        // would rebind all fields, including long descriptions and conclusions.
        if (changes[id] === value) return
        if (!dirty) changes = {id: draftIssue.id, formToken: draftIssue.formToken}
        changes[id] = value
        dirty = true
        controller.queueDetailsDraft(draftIssue.id, changes)
    }
    function syncTrackedDurationInputs() {
        const totalMinutes = Math.floor(Number(
            controller.selectedIssue.trackedMilliseconds || 0) / 60000)
        trackedHours.value = Math.floor(totalMinutes / 60)
        trackedMinutes.value = totalMinutes % 60
    }
    function reloadTrackedDuration() {
        draftIssue = Object.assign({}, controller.selectedIssue)
        syncTrackedDurationInputs()
    }
    function reload() {
        loadingForm = true
        dirty = restored = loadFailed = false
        changes = ({})
        reloadTrackedDuration()
        loadingForm = false
    }
    function restoreForm() {
        reload()
        const draft = controller.detailsDraft(draftIssue.id || "")
        loadFailed = !!draft.loadFailed
        if (!draft.id || loadFailed) return
        loadingForm = true
        changes = Object.assign({}, draft)
        draftIssue = Object.assign({}, draftIssue, draft)
        dirty = restored = true
        loadingForm = false
    }
    function save() {
        if (!dirty || controller.selectedIssue.id === undefined) return true
        saving = true
        const saved = controller.saveIssue(Object.assign({}, draftIssue, changes))
        saving = false
        if (!saved) return false
        reload()
        return true
    }
    function discard() {
        if (!controller.discardDetailsDraft(draftIssue.id)) return false
        reload()
        return true
    }
    function flush() {
        return !dirty || controller.flushDrafts()
    }
    function requestClose() {
        if (dirty) leave.open()
        else close()
    }
    Dialog {
        id: leave
        objectName: "leaveDetailsDialog"
        implicitWidth: 420
        title: "事件信息尚未保存"
        modal: true
        anchors.centerIn: parent
        contentItem: RowLayout {
            Button { text: "继续编辑"; onClicked: leave.close() }
            Button {
                text: "放弃修改"
                onClicked: if (root.discard()) { leave.close(); root.close() }
            }
            Button {
                text: "保留草稿并关闭"
                highlighted: true
                onClicked: if (root.flush()) { leave.close(); root.close() }
            }
        }
    }

    title: "编辑事件"
    modal: true
    anchors.centerIn: parent
    width: Math.min(parent.width - 48, 820)
    height: Math.min(parent.height - 48, 720)
    closePolicy: Popup.NoAutoClose
    onOpened: restoreForm()
    onAboutToHide: { leave.close(); flush() }
    onClosed: { dirty = false; changes = ({}); draftIssue = ({}) }

    Shortcut {
        sequences: [StandardKey.Cancel]
        enabled: root.opened && !leave.visible && !timeSessionsDialog.visible
        onActivated: root.requestClose()
    }

    footer: DialogButtonBox {
        Button {
            text: root.dirty ? "关闭…" : "关闭"
            onClicked: root.requestClose()
        }
        Button {
            objectName: "saveIssueDetailsButton"
            text: "保存"
            highlighted: true
            enabled: root.dirty && !root.saving && !root.conflict
            onClicked: if (root.save()) root.close()
        }
    }

    ScrollView {
        id: detailsScroll
        anchors.fill: parent
        clip: true
        enabled: !root.loadFailed
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            width: detailsScroll.availableWidth
            spacing: 12

            Label {
                Layout.fillWidth: true
                visible: root.restored || root.conflict || root.loadFailed
                wrapMode: Text.Wrap
                text: root.loadFailed ? "草稿读取失败，为避免覆盖请关闭后重试。" :
                      root.conflict ? "事件已在其他窗口修改。请复制草稿内容，放弃草稿后重新核对最新信息。" :
                      "已恢复未提交的草稿。点击保存后才会更新事件。"
            }
            EventFormFields {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                controller: root.controller
                values: root.draftIssue
                enableDescriptionImages: true
                onFieldEdited: (fieldId, value) => root.setDraftField(fieldId, value)
                onDescriptionImagePasteRequested:
                    root.controller.addDescriptionClipboardImage()
                onDescriptionImageDropped: function(source) {
                    root.controller.addDescriptionImage(source)
                }
            }

            Flow {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(0, childrenRect.height)
                spacing: 8
                Repeater {
                    model: root.controller.descriptionAttachments
                    delegate: Frame {
                        required property var modelData
                        width: 160
                        height: 138
                        ColumnLayout {
                            anchors.fill: parent
                            Image {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                source: root.visible ? modelData.url : ""
                                sourceSize: Qt.size(320, 276)
                                asynchronous: true
                                cache: true
                                fillMode: Image.PreserveAspectFit
                                autoTransform: true
                                MouseArea {
                                    anchors.fill: parent
                                    onDoubleClicked: root.controller.openAttachment(modelData.url)
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    elide: Text.ElideMiddle
                                }
                                ToolButton {
                                    text: "×"
                                    onClicked: root.controller.deleteAttachment(modelData.id)
                                }
                            }
                        }
                    }
                }
            }
            RowLayout {
                Button {
                    objectName: "descriptionPasteImageButton"
                    text: "粘贴图片"
                    onClicked: root.controller.addDescriptionClipboardImage()
                }
                Button {
                    objectName: "descriptionChooseImageButton"
                    text: "选择图片…"
                    onClicked: descriptionImageDialog.open()
                }
                Label { text: "也可以拖放图片；双击缩略图打开"; color: palette.mid }
                Item { Layout.fillWidth: true }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: palette.midlight }

            GridLayout {
                id: progressGrid
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                columns: width >= 620 ? 2 : 1
                uniformCellWidths: true
                columnSpacing: 14
                rowSpacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignTop
                    Label {
                        text: "事件进展"
                        font.bold: true
                        Layout.preferredHeight: root.fieldLabelHeight
                        verticalAlignment: Text.AlignVCenter
                    }
                    ListView {
                        id: progressHistory
                        objectName: "issueProgressHistory"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: 150
                        Layout.minimumHeight: 150
                        Layout.maximumHeight: 150
                        clip: true
                        spacing: 6
                        model: root.visible ? root.controller.timeline.filter(row => row.type === "progress") : []
                        delegate: Frame {
                            id: progressFrame
                            required property var modelData
                            width: progressHistory.width
                            height: progressItem.implicitHeight + 14
                            ColumnLayout {
                                id: progressItem
                                anchors.fill: parent
                                anchors.margins: 7
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.occurredAt
                                    color: palette.mid
                                    font.pixelSize: 11
                                }
                                TextEdit {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    Layout.preferredHeight: contentHeight
                                    text: modelData.content
                                    readOnly: true
                                    textFormat: TextEdit.MarkdownText
                                    wrapMode: TextEdit.Wrap
                                    selectByMouse: true
                                    activeFocusOnPress: true
                                    persistentSelection: true
                                    color: progressFrame.palette.text
                                    selectedTextColor: progressFrame.palette.highlightedText
                                    selectionColor: progressFrame.palette.highlight
                                    onLinkActivated: link => Qt.openUrlExternally(link)
                                }
                            }
                        }
                        Label {
                            anchors.centerIn: parent
                            visible: progressHistory.count === 0
                            text: "尚未记录进展"
                            color: palette.mid
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignTop
                    Label {
                        text: "事件结论"
                        font.bold: true
                        Layout.preferredHeight: root.fieldLabelHeight
                        verticalAlignment: Text.AlignVCenter
                    }
                    TextArea {
                        objectName: "issueConclusionEditor"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: 150
                        Layout.minimumHeight: 150
                        Layout.maximumHeight: 150
                        text: root.draftIssue.conclusion || ""
                        wrapMode: TextEdit.Wrap
                        placeholderText: "根因、解决结果或最终结论"
                        onTextChanged: if (activeFocus)
                            root.setDraftField("conclusion", text)
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignTop
                    Label {
                        text: "事件时间"
                        font.bold: true
                        Layout.preferredHeight: root.fieldLabelHeight
                        verticalAlignment: Text.AlignVCenter
                    }
                    TextField {
                        objectName: "issueCreatedAtEditor"
                        Layout.fillWidth: true
                        Layout.preferredHeight: root.fieldControlHeight
                        Layout.minimumHeight: root.fieldControlHeight
                        Layout.maximumHeight: root.fieldControlHeight
                        text: root.draftIssue.created_at || ""
                        placeholderText: "yyyy-MM-dd HH:mm"
                        selectByMouse: true
                        onTextEdited: root.setDraftField("created_at", text)
                    }
                    Label {
                        text: "使用本机时区，不能晚于当前时间"
                        color: palette.mid
                        font.pixelSize: 11
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignTop
                    Label {
                        text: "解决时间"
                        font.bold: true
                        Layout.preferredHeight: root.fieldLabelHeight
                        verticalAlignment: Text.AlignVCenter
                    }
                    TextField {
                        objectName: "issueResolvedAtEditor"
                        Layout.fillWidth: true
                        Layout.preferredHeight: root.fieldControlHeight
                        Layout.minimumHeight: root.fieldControlHeight
                        Layout.maximumHeight: root.fieldControlHeight
                        text: root.draftIssue.resolved_at || ""
                        placeholderText: root.draftIssue.status === "completed"
                            ? "yyyy-MM-dd HH:mm" : "完成事件后自动填写"
                        enabled: root.draftIssue.status === "completed"
                        selectByMouse: true
                        onTextEdited: root.setDraftField("resolved_at", text)
                    }
                    Label {
                        text: root.draftIssue.status === "completed"
                            ? "使用本机时区，可手工校正"
                            : "仅完成状态可修改"
                        color: palette.mid
                        font.pixelSize: 11
                    }
                }
            }

            Label { text: "累计处理时间"; font.bold: true }
            RowLayout {
                Layout.fillWidth: true
                SpinBox {
                    id: trackedHours
                    objectName: "trackedHoursEditor"
                    from: 0
                    to: 99999
                    editable: true
                    enabled: !root.controller.selectedIssue.timerRunning
                }
                Label { text: "小时" }
                SpinBox {
                    id: trackedMinutes
                    objectName: "trackedMinutesEditor"
                    from: 0
                    to: 59
                    editable: true
                    enabled: !root.controller.selectedIssue.timerRunning
                }
                Label { text: "分钟" }
                Button {
                    objectName: "saveTrackedDurationButton"
                    text: "保存计时"
                    enabled: !root.controller.selectedIssue.timerRunning
                    onClicked: {
                        if (root.controller.setSelectedIssueTrackedDuration(
                                trackedHours.value, trackedMinutes.value)) {
                            const totalMinutes = Math.floor(Number(
                                root.controller.selectedIssue.trackedMilliseconds || 0) / 60000)
                            trackedHours.value = Math.floor(totalMinutes / 60)
                            trackedMinutes.value = totalMinutes % 60
                        }
                    }
                }
                Item { Layout.fillWidth: true }
            }
            Label {
                Layout.fillWidth: true
                text: root.controller.selectedIssue.timerRunning
                    ? "计时进行中，请先暂停计时再修改。"
                    : "后续计时会从此累计值继续增加。"
                color: root.controller.selectedIssue.timerRunning ? palette.accent : palette.mid
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    objectName: "openTimeSessionsButton"
                    text: "计时明细…"
                    onClicked: timeSessionsDialog.open()
                }
                Label {
                    text: root.controller.selectedTimeSessions.length + " 个计时段"
                    color: palette.mid
                }
                Label {
                    visible: root.controller.selectedIssue.timerRunning === true
                    text: "当前计时段正在运行"
                    color: palette.accent
                }
                Item { Layout.fillWidth: true }
            }
        }
    }

    FileDialog {
        id: descriptionImageDialog
        title: "选择事件描述图片"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"]
        onAccepted: root.controller.addDescriptionImage(selectedFile)
    }

    TimeSessionsDialog {
        id: timeSessionsDialog
        controller: root.controller
        onClosed: root.syncTrackedDurationInputs()
    }

    Connections {
        target: root.controller
        function onSelectedIssueChanged() {
            if (!root.opened || root.saving) return
            if (root.draftIssue.id !== root.controller.selectedIssue.id) root.close()
            else if (!root.dirty) root.restoreForm()
        }
    }
}
