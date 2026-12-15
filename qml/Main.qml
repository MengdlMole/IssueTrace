import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: root
    width: 1180
    height: 760
    minimumWidth: 900
    minimumHeight: 600
    visible: true
    title: Qt.application.displayName + " · "
           + (currentPage === 0 ? "事件管理" : currentPage === 1 ? "事件记录" : "事件日历")
    property double clockNow: Date.now()
    property int currentPage: 0
    property var quickDraft: ({priority: "normal"})

    property url pendingRestoreFolder: ""
    property url pendingUpdateArchive: ""
    property string pendingDeleteIssueId: ""
    property string pendingDeleteIssueTitle: ""
    property string pendingDeleteTimelineId: ""
    property string pendingDeleteTimelinePreview: ""
    property string pendingPermanentDeleteKind: ""
    property string pendingPermanentDeleteId: ""
    property string pendingPermanentDeleteTitle: ""
    readonly property var statusOptions: [
        { value: "pending", label: "待处理" },
        { value: "investigating", label: "处理中" },
        { value: "waiting", label: "等待" },
        { value: "completed", label: "已完成" }
    ]
    readonly property var timelineTypeOptions: [
        { value: "note", label: "记录" },
        { value: "progress", label: "进展" },
        { value: "conclusion", label: "结论" }
    ]

    function liveSelectedIssue() {
        const selectedId = App.selectedIssue.id
        for (let i = 0; i < App.issues.length; ++i)
            if (App.issues[i].id === selectedId) return App.issues[i]
        for (let i = 0; i < App.editorIssues.length; ++i)
            if (App.editorIssues[i].id === selectedId) return App.editorIssues[i]
        return App.selectedIssue
    }
    function selectIssue(id) {
        if (!issueDetails.flush()) return
        timelineComposer.saveDraft()
        App.selectIssue(id)
        currentPage = 1
    }
    function editIssue(id) {
        if (!issueDetails.flush()) return
        timelineComposer.saveDraft()
        App.selectIssue(id)
        currentPage = 0
        issueDetails.open()
    }
    function showManagement() {
        if (!issueDetails.flush()) return
        timelineComposer.saveDraft()
        currentPage = 0
    }
    function showCalendar() {
        if (!issueDetails.flush()) return
        timelineComposer.saveDraft()
        currentPage = 2
    }
    function markStatus(status) {
        if (!issueDetails.flush()) return
        App.setSelectedIssueStatus(status)
    }
    function createIssue(startNow) {
        timelineComposer.saveDraft()
        if (!App.createQuickIssue(quickDraft.title || "", quickDraft.reporter || "",
                                  quickDraft.assignee || "",
                                  quickDraft.group_name || "",
                                  quickDraft.tags || "",
                                  quickDraft.version || "",
                                  quickDraft.service || "",
                                  quickDraft.priority || "normal",
                                  quickDraft.original_problem || "",
                                  quickDraft.ticket || "")) return
        if (startNow) App.setSelectedIssueStatus("investigating")
        quickCreate.close()
        currentPage = 1
        timelineComposer.forceInputFocus()
    }
    function openCustomReminder() {
        customReminderValue.text = Qt.formatDateTime(
            new Date(Date.now() + 2 * 60 * 60 * 1000), "yyyy-MM-dd HH:mm")
        customReminderError.text = ""
        customReminderDialog.open()
    }
    function requestIssueDeletion(issueId, issueTitle) {
        pendingDeleteIssueId = issueId
        pendingDeleteIssueTitle = issueTitle
        deleteIssueConfirm.open()
    }
    function requestTimelineDeletion(entryId, preview) {
        pendingDeleteTimelineId = entryId
        pendingDeleteTimelinePreview = preview
        deleteTimelineConfirm.open()
    }
    function requestPermanentDeletion(kind, id, title) {
        pendingPermanentDeleteKind = kind
        pendingPermanentDeleteId = id
        pendingPermanentDeleteTitle = title
        permanentDeleteConfirm.open()
    }
    function trackedDurationText() {
        let value = Number(App.selectedIssue.trackedMilliseconds || 0)
        if (App.selectedIssue.timerRunning)
            value += Math.max(0, clockNow - Number(App.selectedIssue.timerStartedAtMs || clockNow))
        const seconds = Math.floor(value / 1000)
        const hours = Math.floor(seconds / 3600)
        const minutes = Math.floor((seconds % 3600) / 60)
        const rest = seconds % 60
        return (hours > 0 ? hours + ":" : "")
            + String(minutes).padStart(2, "0") + ":" + String(rest).padStart(2, "0")
    }

    onClosing: function(close) {
        if (!issueDetails.flush() || !App.flushDrafts()) {
            close.accepted = false
            return
        }
        timelineComposer.saveDraft()
    }
    readonly property string progressTarget: currentPage === 0
        ? (inbox.expandedId || (App.issues.some(row => row.id === App.selectedIssue.id)
                                ? App.selectedIssue.id : ""))
        : (App.selectedIssue.id || "")
    function writeProgress(issueId) {
        if (!issueId || !issueDetails.flush()) return
        if (App.selectedIssue.id !== issueId) {
            timelineComposer.saveDraft()
            App.selectIssue(issueId)
        }
        if (App.selectedIssue.id !== issueId) return
        currentPage = 1
        timelineSearch.clear()
        timelineKind.currentIndex = 0
        timelineComposer.focusProgress()
    }
    Shortcut { sequences: [StandardKey.New]; enabled: !root.Overlay.overlay.visible; onActivated: quickCreate.begin() }
    Shortcut {
        sequence: "Ctrl+Shift+J"
        enabled: !root.Overlay.overlay.visible && !!root.progressTarget
        onActivated: root.writeProgress(root.progressTarget)
    }

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            Label {
                text: "IssueTrace " + App.appVersion
                font.pixelSize: 20
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                text: "记下来 · 持续跟进 · 到时提醒"
                color: palette.mid
            }
            Rectangle {
                id: navigationTabs
                objectName: "mainNavigationTabs"
                property int currentIndex: root.currentPage
                Layout.preferredWidth: 330
                Layout.preferredHeight: 38
                color: root.palette.midlight
                radius: 7
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 3
                    spacing: 3
                Rectangle {
                    id: managementTab
                    objectName: "managementTab"
                    property bool checked: root.currentPage === 0
                    function activate() { root.showManagement() }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 5
                    color: checked ? root.palette.highlight : "transparent"
                    Label {
                        anchors.centerIn: parent
                        text: "事件管理"
                        color: managementTab.checked ? root.palette.highlightedText : root.palette.text
                        font.bold: managementTab.checked
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: managementTab.activate()
                    }
                }
                Rectangle {
                    id: recordTab
                    objectName: "recordTab"
                    property bool checked: root.currentPage === 1
                    enabled: App.selectedIssue.id !== undefined
                    function activate() { if (enabled) root.currentPage = 1 }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 5
                    color: checked ? root.palette.highlight : "transparent"
                    opacity: enabled ? 1 : 0.45
                    Label {
                        anchors.centerIn: parent
                        text: "事件记录"
                        color: recordTab.checked ? root.palette.highlightedText : root.palette.text
                        font.bold: recordTab.checked
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: recordTab.enabled
                        cursorShape: Qt.PointingHandCursor
                        onClicked: recordTab.activate()
                    }
                }
                Rectangle {
                    id: calendarTab
                    objectName: "calendarTab"
                    property bool checked: root.currentPage === 2
                    function activate() { root.showCalendar() }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 5
                    color: checked ? root.palette.highlight : "transparent"
                    Label {
                        anchors.centerIn: parent
                        text: "事件日历"
                        color: calendarTab.checked ? root.palette.highlightedText : root.palette.text
                        font.bold: calendarTab.checked
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: calendarTab.activate()
                    }
                }
                }
            }
            Label {
                visible: issueDetails.dirty
                text: "有未保存修改"
                color: "#b66a00"
            }
            Button {
                text: root.width < 1050 && teamInbox.unread ?
                    "待办 · 未读 " + teamInbox.unread + (teamInbox.incomplete ? " *" : "") : teamInbox.badgeText
                Accessible.name: teamInbox.badgeText
                ToolTip.visible: hovered
                ToolTip.text: teamInbox.badgeText + " · " + teamInbox.badgeHint
                enabled: !App.materialJobActive
                onClicked: teamInbox.open()
            }
            Button { text: "工具"; onClicked: toolsMenu.popup() }
            Button {
                id: quickCreateButton
                objectName: "quickCreateButton"
                text: "+ 记录事件"
                onClicked: quickCreate.begin()
                contentItem: Label {
                    text: quickCreateButton.text
                    color: root.palette.highlightedText
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 7
                    color: root.palette.highlight
                    opacity: quickCreateButton.down ? 0.82
                        : quickCreateButton.hovered ? 0.92 : 1
                }
            }
        }
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: root.currentPage

        IssueInbox {
            id: inbox
            onProgressRequested: issueId => root.writeProgress(issueId)
            controller: App
            selectedIssueId: App.selectedIssue.id || ""
            statusOptions: root.statusOptions
            onIssueRequested: issueId => root.selectIssue(issueId)
            onEditIssueRequested: issueId => root.editIssue(issueId)
            onDeleteIssueRequested: (issueId, issueTitle) =>
                root.requestIssueDeletion(issueId, issueTitle)
        }

        SplitView {
            IssueEditorList {
                clockNow: root.clockNow
                SplitView.preferredWidth: 320
                SplitView.minimumWidth: 265
                SplitView.maximumWidth: 430
                controller: App
                selectedIssueId: App.selectedIssue.id || ""
                statusOptions: root.statusOptions
                onIssueRequested: issueId => root.selectIssue(issueId)
            }

            Pane {
                SplitView.fillWidth: true
                SplitView.minimumWidth: 560
                padding: 14

            ColumnLayout {
                anchors.fill: parent
                visible: App.selectedIssue.id !== undefined
                spacing: 9

                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        text: "‹ 返回管理"
                        onClicked: root.showManagement()
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            textFormat: Text.PlainText
                            text: App.selectedIssue.title || ""
                            font.pixelSize: 22
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: "事件已记录 " + (root.liveSelectedIssue().ageText || "")
                                + " · 当前状态停留 "
                                + (root.liveSelectedIssue().statusDurationText || "")
                            ToolTip.visible: statusHover.hovered && truncated
                            ToolTip.text: text
                            HoverHandler { id: statusHover }
                            color: palette.text
                            opacity: 0.74
                        }
                    }
                    Button { text: "更多信息"; onClicked: issueDetails.open() }
                    Label {
                        text: root.trackedDurationText()
                        font.family: "monospace"
                        font.bold: true
                    }
                    Button {
                        text: App.selectedIssue.timerRunning ? "暂停计时" : "开始计时"
                        highlighted: App.selectedIssue.timerRunning === true
                        onClicked: {
                            if (App.selectedIssue.timerRunning) return App.pauseSelectedIssueTimer()
                            timerChoice.others = App.otherRunningTimers()
                            if (timerChoice.others.length) timerChoice.open()
                            else App.startSelectedIssueTimer(false)
                        }
                    }
                    QuietButton {
                        text: "操作 ▾"
                        onClicked: eventMenu.popup()
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: !!App.selectedIssue.relaySource
                    enabled: !App.materialJobActive
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        textFormat: Text.PlainText
                        text: (App.selectedIssue.relaySource || "") + " · " + relayReturn.returnStatus
                        elide: Text.ElideRight
                        ToolTip.visible: teamHover.hovered && truncated
                        ToolTip.text: text
                        HoverHandler { id: teamHover }
                    }
                    QuietButton { text: "团队状态"; onClicked: teamInbox.openLinked(App.selectedIssue) }
                    QuietButton { text: "回传"; onClicked: relayReturn.begin(0) }
                    QuietButton { text: "移交"; onClicked: relayReturn.begin(1) }
                    QuietButton { text: "团队结案"; onClicked: relayReturn.begin(2) }
                }

                RowLayout {
                    Layout.fillWidth: true
                    ButtonGroup { id: statusButtonGroup; exclusive: true }
                    Button {
                        objectName: "statusPendingButton"
                        text: "待处理"
                        checkable: true
                        checked: App.selectedIssueStatus === "pending"
                        highlighted: checked
                        ButtonGroup.group: statusButtonGroup
                        onClicked: root.markStatus("pending")
                    }
                    Button {
                        objectName: "statusInvestigatingButton"
                        text: "开始处理"
                        checkable: true
                        checked: App.selectedIssueStatus === "investigating"
                        highlighted: checked
                        ButtonGroup.group: statusButtonGroup
                        onClicked: root.markStatus("investigating")
                    }
                    Button {
                        objectName: "statusWaitingButton"
                        text: "等待"
                        checkable: true
                        checked: App.selectedIssueStatus === "waiting"
                        highlighted: checked
                        ButtonGroup.group: statusButtonGroup
                        onClicked: root.markStatus("waiting")
                    }
                    Button {
                        objectName: "statusCompletedButton"
                        text: "完成"
                        checkable: true
                        checked: App.selectedIssueStatus === "completed"
                        highlighted: checked
                        ButtonGroup.group: statusButtonGroup
                        onClicked: root.markStatus("completed")
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        visible: (App.selectedIssue.remindAt || "").length > 0
                        readonly property bool due: Number(App.selectedIssue.remindAtMs || 0) <= root.clockNow
                        Layout.minimumWidth: 0
                        elide: Text.ElideRight
                        text: (due ? "已到期 " : "提醒 ") + App.selectedIssue.remindAt
                        color: due ? palette.text : Qt.alpha(palette.text, 0.76)
                        font.bold: due
                        ToolTip.visible: hoverReminder.hovered && truncated
                        ToolTip.text: text
                        HoverHandler { id: hoverReminder }
                    }
                    Button { text: "稍后提醒 ▾"; onClicked: reminderMenu.popup() }
                }

                TimelineComposer {
                    id: timelineComposer
                    onEntryAdded: {
                        timelineSearch.clear()
                        timelineKind.currentIndex = 0
                        const day = App.timelinePage[0]?.occurredAt.slice(0, 10)
                        if (day && timelineList.collapsedDays[day]) timelineList.toggleDay(day)
                        Qt.callLater(() => timelineList.positionViewAtBeginning())
                    }
                    controller: App
                    typeOptions: root.timelineTypeOptions
                }

                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: (timelineList.filtering ? "匹配 " + App.timelineMatches : "时间线 " + timelineList.matches.length) + "/" + App.timelineTotal
                        font.pixelSize: 15
                        font.bold: true
                    }
                    TextField {
                        id: timelineSearch
                        objectName: "timelineSearch"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 80
                        placeholderTextColor: Qt.alpha(palette.text, 0.7)
                        placeholderText: "查找内容、附件名"
                        selectByMouse: true
                        Keys.onEscapePressed: clear()
                    }
                    ComboBox {
                        id: timelineKind
                        Accessible.name: "记录类型"
                        textRole: "label"; valueRole: "value"
                        model: [{label:"全部类型",value:""}].concat(root.timelineTypeOptions)
                    }
                    QuietButton {
                        text: "重置"
                        enabled: !!timelineSearch.text || timelineKind.currentIndex > 0
                        onClicked: { timelineSearch.clear(); timelineKind.currentIndex = 0 }
                    }
                }

                TimelineList {
                    id: timelineList
                    filterText: timelineSearch.text
                    filterType: timelineKind.currentValue || ""
                    controller: App
                    typeOptions: root.timelineTypeOptions
                    onDeleteRequested: (entryId, preview) =>
                        root.requestTimelineDeletion(entryId, preview)
                }
            }

                Label {
                    anchors.centerIn: parent
                    visible: App.selectedIssue.id === undefined
                    text: "请从左侧选择事件\n或按 Ctrl/Cmd + N 快速记录"
                    horizontalAlignment: Text.AlignHCenter
                    color: palette.mid
                }
            }
        }

        IssueCalendar {
            controller: App
            statusOptions: root.statusOptions
            onIssueRequested: issueId => root.selectIssue(issueId)
        }
    }

    footer: ToolBar {
        Label {
            anchors.fill: parent
            anchors.leftMargin: 16
            verticalAlignment: Text.AlignVCenter
            text: App.status
            color: text.indexOf("失败") >= 0 ? "#b42318" : palette.mid
            elide: Text.ElideRight
        }
    }

    Timer { interval: 1000; running: true; repeat: true; onTriggered: root.clockNow = Date.now() }
    Timer { interval: 60000; running: true; repeat: true; onTriggered: App.refreshIssues() }
    Connections {
        target: App
        property string lastId: ""
        function onSelectedIssueChanged() {
            const next = App.selectedIssue.id || ""
            if (lastId === next) return
            lastId = next
            timelineSearch.clear()
            timelineList.collapsedDays = ({})
            timelineKind.currentIndex = 0
            timelineList.positionViewAtBeginning()
        }
    }

    IssueDetailsDialog { id: issueDetails; controller: App }

    Dialog {
        id: quickCreate
        objectName: "quickCreateDialog"
        title: "快速记录事件    " + (Qt.platform.os === "osx" ? "⌘" : "Ctrl") + "+Enter 先记下 · 加 Shift 开始处理"
        property bool expanded: false
        function begin() {
            const saved = App.loadQuickDraft()
            if (!saved.priority) return
            root.quickDraft = saved
            expanded = Object.keys(saved).some(key => key !== "title" && key !== "original_problem"
                && (key !== "priority" || saved[key] !== "normal") && !!saved[key])
            open()
        }
        Connections {
            target: App
            function onWorkspacePathChanged() {
                quickCreate.close()
                root.quickDraft = {priority: "normal"}
            }
        }
        modal: true
        anchors.centerIn: parent
        width: Math.min(parent.width - 60, 780)
        height: Math.min(parent.height - 60, expanded || App.quickDescriptionImages.length ? 650 : 465)
        onOpened: {
            quickScroll.contentItem.contentY = 0
            quickForm.focusTitle()
        }
        onAboutToHide: App.flushDrafts()

        footer: DialogButtonBox {
            Button {
                text: "放弃草稿"
                onClicked: discardQuick.open()
            }
            QuietButton {
                DialogButtonBox.buttonRole: DialogButtonBox.HelpRole
                text: quickCreate.expanded ? "收起更多信息" : "更多信息…"
                onClicked: quickCreate.expanded = !quickCreate.expanded
            }
            Button { text: "暂存关闭"; onClicked: if (App.flushDrafts()) quickCreate.close() }
            Button {
                text: "先记下"
                enabled: (root.quickDraft.title || "").trim().length > 0
                onClicked: root.createIssue(false)
            }
            Button {
                text: "保存并开始处理"
                highlighted: true
                enabled: (root.quickDraft.title || "").trim().length > 0
                onClicked: root.createIssue(true)
            }
        }

        ScrollView {
            id: quickScroll
            anchors.fill: parent
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                width: quickScroll.availableWidth
                spacing: 12
                EventFormFields {
                    id: quickForm
                    Layout.fillWidth: true
                    controller: App
                    values: root.quickDraft
                    showMetadata: quickCreate.expanded
                    compact: true
                    onSubmitQuick: startNow => root.createIssue(startNow)
                    enableDescriptionImages: true
                    onFieldEdited: function(fieldId, value) {
                        const updated = Object.assign({}, root.quickDraft)
                        updated[fieldId] = value
                        root.quickDraft = updated
                        App.queueQuickDraft(updated)
                    }
                    onDescriptionImagePasteRequested:
                        App.addQuickDescriptionClipboardImage()
                    onDescriptionImageDropped: function(source) {
                        App.addQuickDescriptionImage(source)
                    }
                }
                Flow {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.max(0, childrenRect.height)
                    spacing: 8
                    Repeater {
                        model: App.quickDescriptionImages
                        delegate: Frame {
                            required property var modelData
                            width: 150
                            height: 126
                            ColumnLayout {
                                anchors.fill: parent
                                Image {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    source: modelData.url
                                    fillMode: Image.PreserveAspectFit
                                    autoTransform: true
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
                                        onClicked: App.removeQuickDescriptionImage(modelData.id)
                                    }
                                }
                            }
                        }
                    }
                }
                RowLayout {
                    Button {
                        objectName: "quickDescriptionPasteImageButton"
                        text: "粘贴图片"
                        onClicked: App.addQuickDescriptionClipboardImage()
                    }
                    Button {
                        objectName: "quickDescriptionChooseImageButton"
                        text: "选择图片…"
                        onClicked: quickDescriptionImageDialog.open()
                    }
                    Label {
                        text: "可拖放图片 · 本地自动暂存"
                        color: palette.mid
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }
    }

    Dialog {
        id: discardQuick
        title: "放弃快速记录及图片？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: if (App.discardQuickDraft()) quickCreate.close()
    }

    FileDialog {
        id: quickDescriptionImageDialog
        title: "选择事件描述图片"
        fileMode: FileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"]
        onAccepted: App.addQuickDescriptionImage(selectedFile)
    }

    Menu {
        id: reminderMenu
        MenuItem { text: "30 分钟后"; onTriggered: App.remindSelectedIssueIn(30) }
        MenuItem { text: "2 小时后"; onTriggered: App.remindSelectedIssueIn(120) }
        MenuItem { text: "明天此时"; onTriggered: App.remindSelectedIssueIn(1440) }
        MenuItem { text: "自定义时间…"; onTriggered: root.openCustomReminder() }
        MenuSeparator {}
        MenuItem {
            text: "取消提醒"
            enabled: (App.selectedIssue.remindAt || "").length > 0
            onTriggered: App.clearSelectedIssueReminder()
        }
    }
    Dialog {
        id: customReminderDialog
        title: "自定义提醒时间"
        modal: true
        anchors.centerIn: parent
        width: 430

        ColumnLayout {
            anchors.fill: parent
            Label { text: "提醒时间（本机时区）"; font.bold: true }
            TextField {
                id: customReminderValue
                Layout.fillWidth: true
                placeholderText: "yyyy-MM-dd HH:mm"
                selectByMouse: true
                onAccepted: customReminderSave.clicked()
            }
            Label {
                text: "示例：2026-09-16 14:30"
                color: palette.mid
                font.pixelSize: 12
            }
            Label {
                id: customReminderError
                Layout.fillWidth: true
                visible: text.length > 0
                color: "#b42318"
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Button { text: "取消"; onClicked: customReminderDialog.close() }
                Button {
                    id: customReminderSave
                    text: "设置提醒"
                    highlighted: true
                    onClicked: {
                        if (App.remindSelectedIssueAt(customReminderValue.text)) {
                            customReminderDialog.close()
                        } else {
                            customReminderError.text = App.status
                            customReminderValue.forceActiveFocus()
                        }
                    }
                }
            }
        }
        onOpened: customReminderValue.forceActiveFocus()
    }
    Dialog {
        id: timerChoice
        property var others: []
        title: "已有 " + others.length + " 个事件正在计时"
        anchors.centerIn: parent
        width: 440
        modal: true
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: timerChoice.others.slice(0, 3).join("、") + (timerChoice.others.length > 3 ? "…" : "")
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "切换会暂停其他事件。并行计时会将重叠时间分别计入每个事件。"
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { text: "取消"; onClicked: timerChoice.close() }
                Button { text: "并行计时"; onClicked: if (App.startSelectedIssueTimer(false)) timerChoice.close() }
                Button { text: "切换计时"; highlighted: true; onClicked: if (App.startSelectedIssueTimer(true)) timerChoice.close() }
            }
        }
    }

    Dialog {
        id: deleteIssueConfirm
        objectName: "deleteIssueConfirmDialog"
        title: "确认删除事件？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: {
            if (App.deleteIssue(root.pendingDeleteIssueId)) root.currentPage = 0
            root.pendingDeleteIssueId = ""
            root.pendingDeleteIssueTitle = ""
        }
        onRejected: {
            root.pendingDeleteIssueId = ""
            root.pendingDeleteIssueTitle = ""
        }
        ColumnLayout {
            width: 420
            Label {
                Layout.fillWidth: true
                text: root.pendingDeleteIssueTitle
                font.bold: true
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: "删除后事件将进入回收站，并从管理、记录和日历页隐藏。"
                color: palette.mid
                wrapMode: Text.Wrap
            }
        }
    }
    Dialog {
        id: deleteTimelineConfirm
        objectName: "deleteTimelineConfirmDialog"
        title: "确认删除这条记录？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: {
            App.deleteTimelineEntry(root.pendingDeleteTimelineId)
            root.pendingDeleteTimelineId = ""
            root.pendingDeleteTimelinePreview = ""
        }
        onRejected: {
            root.pendingDeleteTimelineId = ""
            root.pendingDeleteTimelinePreview = ""
        }
        ColumnLayout {
            width: 420
            Label {
                Layout.fillWidth: true
                text: root.pendingDeleteTimelinePreview
                maximumLineCount: 4
                elide: Text.ElideRight
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: "该记录将进入回收站；关联的图片和附件会一并隐藏。"
                color: palette.mid
                wrapMode: Text.Wrap
            }
        }
    }
    TrashDialog {
        id: trashDialog
        controller: App
        onPermanentIssueRequested: (issueId, title) =>
            root.requestPermanentDeletion("issue", issueId, title)
        onPermanentTimelineRequested: (entryId, preview) =>
            root.requestPermanentDeletion("timeline", entryId, preview)
    }
    Dialog {
        id: permanentDeleteConfirm
        objectName: "permanentDeleteConfirmDialog"
        title: "确认永久删除？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: {
            if (root.pendingPermanentDeleteKind === "issue")
                App.permanentlyDeleteIssue(root.pendingPermanentDeleteId)
            else if (root.pendingPermanentDeleteKind === "timeline")
                App.permanentlyDeleteTimelineEntry(root.pendingPermanentDeleteId)
            root.pendingPermanentDeleteKind = ""
            root.pendingPermanentDeleteId = ""
            root.pendingPermanentDeleteTitle = ""
        }
        onRejected: {
            root.pendingPermanentDeleteKind = ""
            root.pendingPermanentDeleteId = ""
            root.pendingPermanentDeleteTitle = ""
        }
        ColumnLayout {
            width: 440
            Label {
                Layout.fillWidth: true
                text: root.pendingPermanentDeleteTitle
                font.bold: true
                maximumLineCount: 3
                elide: Text.ElideRight
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: root.pendingPermanentDeleteKind === "issue"
                    ? "事件、全部处理记录及附件文件都会被永久删除，且无法恢复。"
                    : "该记录及其附件文件都会被永久删除，且无法恢复。"
                color: "#b42318"
                wrapMode: Text.Wrap
            }
        }
    }
    FileDialog {
        id: relayArchiveDialog
        property int sourcePage: -1
        property string sourceIssue: ""
        title: "导入 Relay 事件材料"
        nameFilters: ["Relay 材料包 (*.zip)"]
        onAccepted: {
            sourcePage = root.currentPage
            sourceIssue = App.selectedIssue.id || ""
            App.importRelayArchive(selectedFile)
        }
    }
    Connections {
        target: App
        function onRelayImportFinished(issueId) {
            if (!teamInbox.visible && !relayReturn.visible && root.currentPage === relayArchiveDialog.sourcePage &&
                (App.selectedIssue.id || "") === relayArchiveDialog.sourceIssue &&
                !issueDetails.visible && !quickCreate.visible && !trashDialog.visible)
                root.selectIssue(issueId)
        }
    }
    RelayInboxDialog {
        id: teamInbox
        returnActive: relayReturn.visible
        client: TeamSession
        controller: App
        onOpenLocal: id => root.selectIssue(id)
    }
    Menu {
        id: toolsMenu
        MenuItem {
            text: "Relay 收件箱…"
            enabled: !App.materialJobActive
            onTriggered: teamInbox.open()
        }
        MenuItem {
            visible: !!TeamSession.sessionLabel
            text: "断开团队连接 · " + TeamSession.sessionLabel
            onTriggered: TeamSession.logout()
        }
        MenuItem {
            text: "导入 Relay 事件…"
            enabled: !App.materialJobActive
            onTriggered: relayArchiveDialog.open()
        }
        MenuItem {
            text: "回传到 Relay…"
            enabled: !!App.selectedIssue.relaySource && !App.materialJobActive
            onTriggered: relayReturn.begin()
        }
        MenuItem { text: "回收站…"; onTriggered: trashDialog.open() }
        MenuSeparator {}
        MenuItem { text: "验证工作区"; onTriggered: App.verifyWorkspace() }
        MenuItem { text: "切换工作区…"; onTriggered: workspaceDialog.open() }
        MenuItem { text: "创建完整备份…"; onTriggered: backupDialog.open() }
        MenuItem { text: "从备份恢复…"; onTriggered: restoreFolderDialog.open() }
        MenuSeparator {}
        MenuItem { text: "导出事件列表 XLSX…"; onTriggered: xlsxExportDialog.open() }
        MenuItem { text: "从新版压缩包升级…"; onTriggered: updateArchiveDialog.open() }
    }
    Menu {
        id: eventMenu
        MenuItem { text: "计时明细…"; onTriggered: detailSessions.open() }
        MenuItem { text: "归档材料…"; onTriggered: materialArchive.begin() }
        MenuItem { text: "导出事件…"; onTriggered: App.defaultExportPath.length > 0
            ? App.exportMarkdownToDefault() : exportDialog.open() }
        MenuItem { text: "导出设置…"; onTriggered: exportMenu.popup() }
        MenuSeparator {}
        MenuItem { text: "删除事件…"; onTriggered: root.requestIssueDeletion(
            App.selectedIssue.id, App.selectedIssue.title) }
    }
    TimeSessionsDialog { id: detailSessions; objectName: "recordTimeSessions"; controller: App }
    Menu {
        id: exportMenu
        MenuItem {
            text: "导出到默认目录"
            enabled: App.defaultExportPath.length > 0
            onTriggered: App.exportMarkdownToDefault()
        }
        MenuItem {
            text: "选择本次导出目录…"
            onTriggered: exportDialog.open()
        }
        MenuSeparator {}
        MenuItem {
            text: App.defaultExportPath.length > 0
                ? "更改默认导出目录…" : "设置默认导出目录…"
            onTriggered: defaultExportDialog.open()
        }
        MenuItem {
            text: "清除默认导出目录"
            enabled: App.defaultExportPath.length > 0
            onTriggered: App.clearDefaultExportPath()
        }
    }

    FolderDialog {
        id: workspaceDialog
        title: "选择或新建 IssueTrace 工作区"
        onAccepted: App.chooseWorkspace(selectedFolder)
    }
    FolderDialog {
        id: backupDialog
        title: "选择备份保存位置"
        onAccepted: App.backupWorkspace(selectedFolder)
    }
    FolderDialog {
        id: restoreFolderDialog
        title: "选择 IssueTraceBackup 备份目录"
        onAccepted: {
            root.pendingRestoreFolder = selectedFolder
            restoreConfirm.open()
        }
    }
    Dialog {
        id: restoreConfirm
        title: "确认恢复工作区？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: App.restoreWorkspace(root.pendingRestoreFolder)
        Label {
            width: 450
            wrapMode: Text.Wrap
            text: "当前工作区将替换为备份；恢复前会自动创建安全快照。"
        }
    }
    FolderDialog {
        id: exportDialog
        title: "选择事件 Markdown 导出位置"
        onAccepted: App.exportMarkdown(selectedFolder)
    }
    RelayReturnDialog {
        id: relayReturn
        onAboutToShow: teamInbox.stopPoll()
        controller: App
        client: TeamSession
        onUpdateRequested: event => teamInbox.openLinked(event)
    }
    MaterialArchiveDialog {
        id: materialArchive
        controller: App
    }
    FolderDialog {
        id: defaultExportDialog
        title: "设置事件 Markdown 默认导出位置"
        onAccepted: App.setDefaultExportPath(selectedFolder)
    }
    FileDialog {
        id: xlsxExportDialog
        title: "导出事件列表"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Excel 工作簿 (*.xlsx)"]
        defaultSuffix: "xlsx"
        onAccepted: App.exportXlsx(selectedFile)
    }
    FileDialog {
        id: updateArchiveDialog
        title: "选择更高版本的完整 IssueTrace 压缩包"
        fileMode: FileDialog.OpenFile
        nameFilters: ["IssueTrace 发布包 (*.zip *.tar.gz *.tgz)"]
        onAccepted: {
            root.pendingUpdateArchive = selectedFile
            updateConfirm.open()
        }
    }
    Dialog {
        id: updateConfirm
        title: "确认离线升级？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: {
            timelineComposer.saveDraft()
            App.applyUpdate(root.pendingUpdateArchive)
        }
        Label {
            width: 460
            wrapMode: Text.Wrap
            text: "IssueTrace 会先保存当前时间线草稿、校验工作区并创建备份，然后自动退出、替换程序并重新启动。若压缩包无效或新版启动失败，将恢复并重新打开旧版。包内哈希只能检查完整性，不能证明发布者身份；请只使用可信渠道取得且已单独核对 SHA-256 的压缩包。"
        }
    }
}
