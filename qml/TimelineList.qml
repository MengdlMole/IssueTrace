pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ListView {
    id: root
    required property var controller
    required property var typeOptions
    property var collapsedEntries: ({})
    property var entryDrafts: ({})
    Component.onCompleted: entryDrafts = controller.loadEntryDrafts()
    property string pendingAttachmentId: ""
    property string pendingAttachmentName: ""
    property string textAttachmentEntryId: ""
    signal deleteRequested(string entryId, string preview)
    signal savedDraftCleared(string entryId)

    Connections {
        target: root.controller
        function onWorkspacePathChanged() {
            root.entryDrafts = root.controller.loadEntryDrafts()
            root.collapsedDays = ({})
            root.collapsedEntries = ({})
        }
    }

    function typeLabel(value) {
        for (let i = 0; i < typeOptions.length; ++i)
            if (typeOptions[i].value === value) return typeOptions[i].label
        return value
    }
    function isCollapsed(entryId) {
        return collapsedEntries[entryId] === true
    }
    function toggleCollapsed(entryId) {
        const next = Object.assign({}, collapsedEntries)
        next[entryId] = !isCollapsed(entryId)
        collapsedEntries = next
    }
    function beginRename(attachmentId, attachmentName) {
        pendingAttachmentId = attachmentId
        pendingAttachmentName = attachmentName
        renameAttachmentDialog.open()
    }
    function beginTextAttachment(entryId) {
        textAttachmentEntryId = entryId
        textAttachmentName.text = "文本附件.txt"
        textAttachmentContent.text = controller.clipboardText()
        textAttachmentDialog.open()
    }

    objectName: "detailScroll"
    Layout.fillWidth: true
    Layout.fillHeight: true
    clip: true
    spacing: 10
    reuseItems: true
    property string filterText: ""
    property string filterType: ""
    property var collapsedDays: ({})
    readonly property bool filtering: !!filterType || !!filterText.trim()
    footer: Item {
        width: root.width
        height: visible ? more.implicitHeight + 16 : 0
        visible: root.controller.timelinePage.length < root.controller.timelineMatches
        QuietButton {
            id: more
            objectName: "loadEarlierRecords"
            anchors.centerIn: parent
            text: "加载更早记录（剩余 " + (root.controller.timelineMatches - root.controller.timelinePage.length) + " 条）"
            onClicked: {
                const previous = root.count
                if (root.controller.loadMoreTimeline()) {
                    root.forceLayout()
                    root.positionViewAtIndex(Math.min(previous, root.count - 1), ListView.Beginning)
                }
            }
        }
    }
    readonly property var matches: controller.timelinePage
    readonly property var dayCounts: controller.timelineDayCounts
    function toggleDay(day) {
        const next = Object.assign({}, collapsedDays)
        if (next[day]) delete next[day]
        else next[day] = true
        collapsedDays = next
    }
    function resetGrouping() {
        if (Object.keys(collapsedDays).length) collapsedDays = ({})
        positionViewAtBeginning()
    }
    function applyFilter() {
        if (!controller) return
        controller.filterTimeline(filterText, filterType)
        resetGrouping()
    }
    onFilterTextChanged: applyFilter()
    onFilterTypeChanged: applyFilter()
    model: {
        if (!Object.keys(collapsedDays).length) return matches
        const seen = new Set()
        return matches.filter(row => {
            const day = row.occurredAt.slice(0, 10)
            if (!collapsedDays[day]) return true
            if (seen.has(day)) return false
            seen.add(day)
            return true
        })
    }
    Label {
        anchors.centerIn: parent
        visible: root.count === 0 && root.controller.timelineTotal > 0
        text: "没有匹配的记录，请调整关键词或类型"
    }

    delegate: Control {
        id: timelineFrame
        objectName: "timelineFrame"
        required property var modelData
        required property int index
        readonly property string day: modelData.occurredAt.slice(0, 10)
        readonly property bool firstOfDay: index === 0 || (index > 0 && root.model[index - 1]?.occurredAt.slice(0, 10) !== day)
        readonly property bool dayClosed: !!root.collapsedDays[day]
        readonly property string recordId: modelData.id
        property bool editing: false
        property double baseVersion: -1
        property bool editorReady: false
        property bool pooled: false
        Component.onCompleted: {
            editorReady = true
            loadDraft()
        }
        onRecordIdChanged: loadDraft()
        ListView.onPooled: {
            pooled = true
            editing = false
        }
        ListView.onReused: {
            pooled = false
            loadDraft()
        }
        Connections {
            target: root
            function onEntryDraftsChanged() { timelineFrame.loadDraft() }
            function onSavedDraftCleared(entryId) {
                if (timelineFrame.recordId === entryId) timelineFrame.loadDraft()
            }
        }
        readonly property bool collapsed: root.isCollapsed(modelData.id)
        readonly property bool longRecord: modelData.content.length > 420 ||
                                                   modelData.content.split("\n").length > 7
        width: Math.max(0, root.width - 2)
        height: implicitHeight
        implicitHeight: frameBody.implicitHeight + topPadding + bottomPadding
        leftPadding: 13
        rightPadding: 13
        topPadding: 12
        bottomPadding: 16

        background: Rectangle {
            radius: 10
            color: timelineFrame.palette.base
            border.width: 1
            border.color: timelineFrame.palette.midlight
        }

        function toggleEditing() {
            if (editing) {
                root.controller.queueEntryDraft(recordId, {})
                delete root.entryDrafts[recordId]
                editing = false
            } else {
                root.entryDrafts[recordId] = {
                    content: modelData.content, occurredAt: modelData.occurredAt,
                    type: modelData.type, version: modelData.entryVersion
                }
                loadDraft()
                editContent.forceActiveFocus()
            }
        }
        function loadDraft() {
            if (!editorReady || pooled) return
            editing = false
            const draft = root.entryDrafts[recordId]
            if (!draft) return
            baseVersion = draft.version ?? -1
            editContent.text = draft.content
            editOccurredAt.text = draft.occurredAt
            editType.currentIndex = editType.indexOfValue(draft.type)
            editing = true
        }
        function updateDraft(field, value) {
            if (!editing) return
            const draft = root.entryDrafts[recordId]
            if (!draft || draft[field] === value) return
            draft[field] = value
            root.controller.queueEntryDraft(recordId, draft)
        }
        function saveEditing() {
            const id = recordId
            const draft = root.entryDrafts[id]
            if (!editing || !draft) return
            if (root.controller.saveTimelineEntry(id, draft.type, draft.content,
                                                  draft.occurredAt, baseVersion)) {
                delete root.entryDrafts[id]
                // The controller can replace the delegate during the save.
                Qt.callLater(root.savedDraftCleared, id)
            } else {
                root.controller.queueEntryDraft(id, draft)
                root.controller.flushDrafts()
            }
        }

        Menu {
            id: recordMenu
            MenuItem {
                objectName: "timelineDeleteButton"
                text: "删除记录…"
                onTriggered: root.deleteRequested(timelineFrame.modelData.id,
                                                  timelineFrame.modelData.content)
            }
        }

        contentItem: ColumnLayout {
            id: frameBody
            spacing: 8
            QuietButton {
                visible: timelineFrame.firstOfDay
                text: (timelineFrame.dayClosed ? "▸  " : "▾  ") + timelineFrame.day +
                      "   ·   " + (root.controller.timelinePage.length < root.controller.timelineMatches
                                    ? "已加载 " : "") + (root.dayCounts[timelineFrame.day] || 0) + " 条"
                onClicked: root.toggleDay(timelineFrame.day)
            }
            ColumnLayout {
            visible: !timelineFrame.dayClosed
            Layout.fillWidth: true
                id: timelineCard
                objectName: "timelineCard"
                spacing: 9
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: root.typeLabel(timelineFrame.modelData.type)
                        font.bold: true
                        color: palette.base.hslLightness < 0.5 ? Qt.lighter(palette.highlight, 2) : Qt.darker(palette.highlight, 1.4)
                    }
                    Label {
                        text: timelineFrame.modelData.occurredAt
                        color: palette.mid
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                    }
                }
                Flow {
                    id: topActions
                    objectName: "timelineTopActions"
                    Layout.fillWidth: true
                    Layout.preferredHeight: childrenRect.height
                    spacing: 6
                    QuietButton {
                        objectName: "timelineEditButton"
                        text: timelineFrame.editing ? "取消编辑" : "编辑"
                        onClicked: timelineFrame.toggleEditing()
                    }
                    QuietButton {
                        objectName: "timelineSaveButton"
                        visible: timelineFrame.editing
                        text: "保存"
                        highlighted: true
                        onClicked: timelineFrame.saveEditing()
                    }
                    QuietButton {
                        text: timelineFrame.collapsed ? "展开" : "折叠"
                        enabled: !timelineFrame.editing
                        onClicked: root.toggleCollapsed(timelineFrame.modelData.id)
                    }
                    QuietButton {
                        text: "更多…"
                        onClicked: recordMenu.popup()
                    }
                }
                Label {
                    visible: !timelineFrame.editing && timelineFrame.collapsed
                    Layout.fillWidth: true
                    text: timelineFrame.modelData.content.replace(/[\r\n]+/g, " ")
                    maximumLineCount: 1
                    elide: Text.ElideRight
                }
                TextEdit {
                    visible: !timelineFrame.editing && !timelineFrame.collapsed
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: contentHeight
                    text: timelineFrame.modelData.content
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.MarkdownText
                    selectByMouse: true
                    activeFocusOnPress: true
                    persistentSelection: true
                    color: timelineFrame.palette.text
                    selectedTextColor: timelineFrame.palette.highlightedText
                    selectionColor: timelineFrame.palette.highlight
                    onLinkActivated: link => Qt.openUrlExternally(link)
                }
                Label {
                    Layout.fillWidth: true
                    visible: timelineFrame.editing && timelineFrame.baseVersion !== timelineFrame.modelData.entryVersion
                    text: "记录版本已变化或无法确认。请先复制草稿，再取消编辑并核对最新内容。"
                    wrapMode: Text.Wrap
                }
                TextArea {
                    id: editContent
                    objectName: "timelineContentEditor"
                    visible: timelineFrame.editing
                    Layout.fillWidth: true
                    wrapMode: TextEdit.Wrap
                    implicitHeight: Math.max(80, contentHeight + 20)
                    onTextChanged: timelineFrame.updateDraft("content", text)
                    Keys.onPressed: function(event) {
                        if (!inputMethodComposing && (event.modifiers & Qt.ControlModifier) &&
                                (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                            event.accepted = true
                            if (!event.isAutoRepeat) timelineFrame.saveEditing()
                        }
                    }
                }
                ColumnLayout {
                    visible: timelineFrame.editing
                    Layout.fillWidth: true
                    spacing: 4
                    Label { text: "记录类型"; font.bold: true }
                    ComboBox {
                        id: editType
                        objectName: "timelineTypeEditor"
                        Accessible.name: "记录类型"
                        Layout.preferredWidth: 140
                        model: root.typeOptions
                        textRole: "label"
                        valueRole: "value"
                        onCurrentValueChanged: {
                            if (currentIndex >= 0)
                                timelineFrame.updateDraft("type", currentValue)
                        }
                    }
                    Label { text: "记录时间（本机时区）"; font.bold: true }
                    TextField {
                        id: editOccurredAt
                        objectName: "timelineOccurredAtEditor"
                        Layout.fillWidth: true
                        placeholderText: "yyyy-MM-dd HH:mm:ss"
                        selectByMouse: true
                        onTextChanged: timelineFrame.updateDraft("occurredAt", text)
                    }
                }
                RowLayout {
                    visible: !timelineFrame.collapsed || timelineFrame.editing
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    Label { text: "附件与证据"; font.bold: true }
                    Label {
                        text: timelineFrame.modelData.attachments.length > 0
                              ? String(timelineFrame.modelData.attachments.length) : ""
                        color: palette.mid
                    }
                    Item { Layout.fillWidth: true }
                }
                Repeater {
                    model: timelineFrame.collapsed && !timelineFrame.editing
                        ? [] : timelineFrame.modelData.attachments
                    delegate: ColumnLayout {
                        id: attachmentRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 5
                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: attachmentRow.modelData.name
                                elide: Text.ElideMiddle
                            }
                            QuietButton {
                                text: "打开"
                                onClicked: root.controller.openAttachment(
                                    attachmentRow.modelData.url)
                            }
                            QuietButton {
                                text: "更多…"
                                Accessible.name: "附件操作"
                                onClicked: attachmentMenu.popup()
                            }
                            Menu {
                                id: attachmentMenu
                                MenuItem {
                                    text: "重命名展示名称…"
                                    onTriggered: root.beginRename(
                                        attachmentRow.modelData.id,
                                        attachmentRow.modelData.name)
                                }
                                MenuItem {
                                    objectName: "copyTimelineAttachmentPath"
                                    text: "复制绝对路径"
                                    onTriggered: root.controller.copyAttachmentAbsolutePath(
                                        attachmentRow.modelData.id)
                                }
                                MenuSeparator {}
                                MenuItem {
                                    text: "删除附件"
                                    onTriggered: root.controller.deleteAttachment(
                                        attachmentRow.modelData.id)
                                }
                            }
                        }
                        Image {
                            visible: attachmentRow.modelData.mimeType.indexOf("image/") === 0
                            source: visible ? attachmentRow.modelData.url : ""
                            Layout.fillWidth: true
                            Layout.maximumWidth: 260
                            Layout.preferredHeight: visible ? 110 : 0
                            fillMode: Image.PreserveAspectFit
                            horizontalAlignment: Image.AlignLeft
                            asynchronous: true
                            sourceSize: Qt.size(520, 220)
                            cache: true
                        }
                    }
                }
                Flow {
                    visible: !timelineFrame.collapsed || timelineFrame.editing
                    Layout.fillWidth: true
                    Layout.preferredHeight: childrenRect.height
                    spacing: 6
                    QuietButton {
                        text: "粘贴截图"
                        onClicked: root.controller.pasteScreenshot(
                            timelineFrame.modelData.id)
                    }
                    QuietButton {
                        text: "文本附件…"
                        onClicked: root.beginTextAttachment(timelineFrame.modelData.id)
                    }
                    QuietButton {
                        text: "选择文件…"
                        onClicked: {
                            attachmentDialog.timelineEntryId = timelineFrame.modelData.id
                            attachmentDialog.open()
                        }
                    }
                }
                Rectangle {
                    visible: (!timelineFrame.collapsed || timelineFrame.editing) &&
                             (timelineFrame.longRecord || timelineFrame.editing)
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    implicitHeight: 1
                    color: timelineFrame.palette.midlight
                }
                Flow {
                    visible: (!timelineFrame.collapsed || timelineFrame.editing) &&
                             (timelineFrame.longRecord || timelineFrame.editing)
                    Layout.fillWidth: true
                    Layout.preferredHeight: childrenRect.height
                    spacing: 6
                    QuietButton {
                        text: timelineFrame.editing ? "取消编辑" : "编辑"
                        onClicked: timelineFrame.toggleEditing()
                    }
                    QuietButton {
                        visible: timelineFrame.editing
                        text: "保存"
                        highlighted: true
                        onClicked: timelineFrame.saveEditing()
                    }
                    QuietButton {
                        text: timelineFrame.collapsed ? "展开" : "折叠"
                        enabled: !timelineFrame.editing
                        onClicked: root.toggleCollapsed(timelineFrame.modelData.id)
                    }
                    QuietButton {
                        text: "更多…"
                        onClicked: recordMenu.popup()
                    }
                }
            }
        }
    }

    Label {
        anchors.centerIn: parent
        visible: root.count === 0 && !root.controller.timelineTotal
        text: "还没有处理记录\n从上方随手记下第一条"
        horizontalAlignment: Text.AlignHCenter
        color: palette.mid
    }

    FileDialog {
        id: attachmentDialog
        property string timelineEntryId: ""
        title: "选择附件（最大 100 MB）"
        fileMode: FileDialog.OpenFile
        onAccepted: root.controller.attachFile(timelineEntryId, selectedFile)
    }

    Dialog {
        id: textAttachmentDialog
        title: "将文本保存为 TXT 附件"
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(680, root.width - 32)
        height: Math.min(560, root.height - 32)
        ColumnLayout {
            anchors.fill: parent
            Label { text: "附件展示名称"; font.bold: true }
            TextField {
                id: textAttachmentName
                Layout.fillWidth: true
                placeholderText: "例如：完整日志.txt（未填写 .txt 时自动补充）"
                selectByMouse: true
            }
            Label { text: "文本内容"; font.bold: true }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                TextArea {
                    id: textAttachmentContent
                    placeholderText: "在这里粘贴日志、SQL 结果或其他长文本"
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                }
            }
            Label {
                text: "展示名称用于 Markdown；工作区中的真实文件名仍由 IssueTrace 管理。"
                color: palette.mid
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
        footer: DialogButtonBox {
            standardButtons: DialogButtonBox.Cancel
            onRejected: textAttachmentDialog.reject()
            Button {
                text: "保存"
                highlighted: true
                enabled: textAttachmentName.text.trim().length > 0 &&
                         textAttachmentContent.text.length > 0
                DialogButtonBox.buttonRole: DialogButtonBox.ApplyRole
                onClicked: {
                    if (root.controller.attachText(root.textAttachmentEntryId,
                                                   textAttachmentName.text,
                                                   textAttachmentContent.text)) {
                        textAttachmentName.clear()
                        textAttachmentContent.clear()
                        textAttachmentDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: renameAttachmentDialog
        title: "重命名附件展示名称"
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(520, root.width - 32)
        onOpened: {
            renameAttachmentName.text = root.pendingAttachmentName
            renameAttachmentName.selectAll()
            renameAttachmentName.forceActiveFocus()
        }
        ColumnLayout {
            anchors.fill: parent
            TextField {
                id: renameAttachmentName
                Layout.fillWidth: true
                selectByMouse: true
            }
            Label {
                Layout.fillWidth: true
                text: "仅修改界面和 Markdown 中的展示名称，不移动或重命名真实文件。"
                color: palette.mid
                wrapMode: Text.Wrap
            }
        }
        footer: DialogButtonBox {
            standardButtons: DialogButtonBox.Cancel
            onRejected: renameAttachmentDialog.reject()
            Button {
                text: "保存"
                highlighted: true
                enabled: renameAttachmentName.text.trim().length > 0
                DialogButtonBox.buttonRole: DialogButtonBox.ApplyRole
                onClicked: {
                    if (root.controller.renameAttachment(
                            root.pendingAttachmentId, renameAttachmentName.text)) {
                        renameAttachmentDialog.close()
                    }
                }
            }
        }
    }
}
