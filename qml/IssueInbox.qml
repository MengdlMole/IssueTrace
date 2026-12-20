import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Pane {
    id: root
    objectName: "issueInbox"
    required property var controller
    required property var statusOptions
    property string selectedIssueId: ""
    property alias selectedGroupPath: filters.groupPath
    property var collapsedGroups: ({})
    property alias compact: filters.compact
    signal progressRequested(string issueId)
    property string returnToId: ""
    Dialog {
        id: reportOptions
        title: "导出 HTML 事件报告"
        modal: true
        anchors.centerIn: parent
        width: Math.min(root.width - 32, 460)
        onOpened: includeContent.checked = false
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "导出当前筛选的 " + issueList.count + " 个事件。报告可离线筛选、排序和打印。"
            }
            CheckBox { id: includeContent; text: "包含最新进展和事件结论正文" }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "概要包含标题、处理人、跟踪单和分类等。报告内的筛选只隐藏行，分享前请核对导出范围。"
                color: root.muted
            }
        }
        footer: DialogButtonBox {
            Button { text: "取消"; onClicked: reportOptions.close() }
            Button {
                text: "选择保存位置…"
                highlighted: true
                onClicked: { reportOptions.close(); reportFile.open() }
            }
        }
    }
    FileDialog {
        id: reportFile
        title: "保存 HTML 事件报告"
        fileMode: FileDialog.SaveFile
        nameFilters: ["HTML 报告 (*.html)"]
        defaultSuffix: "html"
        options: FileDialog.DontConfirmOverwrite
        onAccepted: root.controller.exportHtml(selectedFile, includeContent.checked)
    }
    onIssueRequested: issueId => returnToId = issueId
    onProgressRequested: issueId => returnToId = issueId
    onVisibleChanged: {
        if (!visible || !returnToId) return
        const id = returnToId
        returnToId = ""
        Qt.callLater(() => {
            if (!root.visible) return
            const index = root.controller.issues.findIndex(row => row.id === id)
            if (index < 0) return
            issueList.forceLayout()
            issueList.positionViewAtIndex(index, ListView.Contain)
        })
    }
    readonly property var keywords: (filters.queryText.match(/"[^"]+"|\S+/g) || [])
        .map(t => t.replace(/^"|"$/g, "").toLowerCase()).filter(t => t.length).slice(0, 16)
    function highlight(text) {
        const escape = s => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        const lower = text.toLowerCase()
        let pos = 0, out = ""
        while (pos < text.length) {
            let at = -1, length = 0
            for (const word of keywords) {
                const found = lower.indexOf(word, pos)
                if (found >= 0 && (at < 0 || found < at)) {
                    at = found
                    length = word.length
                }
            }
            if (at < 0) break
            out += escape(text.slice(pos, at)) + '<b><font color="' + accent + '">' +
                   escape(text.slice(at, at + length)) + '</font></b>'
            pos = at + length
        }
        return out + escape(text.slice(pos))
    }
    function excerpt(issue) {
        if (!keywords.length) return ""
        if (issue.searchExcerpt) return issue.searchExcerpt.replace(/\s+/g, " ")
        if (filters.queryScope === "id") return issue.id
        if (filters.queryScope) return ""
        for (const [label, text] of [["描述", issue.originalProblem], ["进展", issue.progress],
                                     ["结论", issue.conclusion]]) {
            if (!text) continue
            const lower = text.toLowerCase()
            for (const word of keywords) {
                const at = lower.indexOf(word)
                if (at >= 0) return label + " · " + (at > 16 ? "…" : "") +
                    text.slice(Math.max(0, at - 16), at + 100).replace(/\s+/g, " ")
            }
        }
        return ""
    }
    property string expandedId: ""
    property bool progressOnly: false
    property var preview: []
    function loadPreview() {
        preview = expandedId ? controller.previewTimeline(expandedId, progressOnly) : []
    }
    function togglePreview(issueId) {
        expandedId = expandedId === issueId ? "" : issueId
        loadPreview()
    }
    readonly property bool dark: palette.base.hslLightness < 0.5
    readonly property color muted: dark ? "#bfc9d6" : "#516075"
    readonly property color accent: dark ? "#9bc6ff" : "#205c9c"
    property string draggedGroupPath: ""
    property string draggedGroupLabel: ""
    property real groupDragListY: -1
    property var activeGroupDragProxy: null
    readonly property bool groupDragUsesMovableProxy: true
    readonly property string selectedIssueStatusText: {
        for (let i = 0; i < controller.issues.length; ++i) {
            const issue = controller.issues[i]
            if (issue.id === selectedIssueId) return statusLabel(issue.status)
        }
        return ""
    }
    signal issueRequested(string issueId)
    signal editIssueRequested(string issueId)
    signal deleteIssueRequested(string issueId, string issueTitle)
    Timer {
        interval: 35
        repeat: true
        running: root.draggedGroupPath !== "" && root.groupDragListY >= 0 &&
                 groupList.contentHeight > groupList.height
        onTriggered: {
            const edge = 42
            const previousY = groupList.contentY
            if (root.groupDragListY < edge) {
                groupList.contentY = Math.max(0, groupList.contentY - 10)
            } else if (root.groupDragListY > groupList.height - edge) {
                groupList.contentY = Math.min(
                    Math.max(0, groupList.contentHeight - groupList.height),
                    groupList.contentY + 10)
            }
            // The drag proxy belongs to a scrolling delegate. Compensate for
            // the content movement so the proxy remains under the pointer.
            if (root.activeGroupDragProxy)
                root.activeGroupDragProxy.y += groupList.contentY - previousY
        }
    }

    function statusLabel(value) {
        for (let i = 0; i < statusOptions.length; ++i)
            if (statusOptions[i].value === value) return statusOptions[i].label
        return value
    }
    function priorityLabel(value) {
        if (value === "urgent") return "紧急"
        if (value === "high") return "高"
        if (value === "low") return "低"
        return "普通"
    }
    function priorityColor(value) {
        if (value === "urgent") return root.dark ? "#ffada3" : "#b42318"
        if (value === "high") return root.dark ? "#ffcd81" : "#934b03"
        if (value === "low") return root.muted
        return root.accent
    }
    function statusColor(value) {
        if (value === "investigating") return root.accent
        if (value === "waiting") return root.dark ? "#ffcd81" : "#934b03"
        if (value === "completed") return root.dark ? "#8de5b8" : "#116739"
        return root.muted
    }
    function durationLabel(milliseconds) {
        const minutes = Math.floor(Number(milliseconds || 0) / 60000)
        if (minutes < 60) return minutes + " 分钟"
        return Math.floor(minutes / 60) + " 小时 " + (minutes % 60) + " 分钟"
    }
    function tagsFor(value) {
        if (!value) return []
        return value.split(",").map(tag => tag.trim()).filter(tag => tag.length > 0)
    }
    function tagSelected(tag) { return filters.tags.includes(tag) }
    function toggleTag(tag) { filters.toggleTag(tag) }
    function selectedGroupLabel() {
        if (selectedGroupPath === "") return "全部事件"
        if (selectedGroupPath === "__default__") return "默认分组"
        return selectedGroupPath.replace(/\//g, "  ›  ")
    }
    function groupVisible(path) {
        const term = groupSearch.text.trim().toLowerCase()
        if (term) return !path || (path === "__default__" ? "默认分组" : path.toLowerCase()).includes(term)
        if (!path || path === "__default__") return true
        const levels = path.split("/")
        let parent = ""
        for (let i = 0; i < levels.length - 1; ++i) {
            parent = parent ? parent + "/" + levels[i] : levels[i]
            if (collapsedGroups[parent]) return false
        }
        return true
    }
    function toggleGroup(path) {
        if (!path) return
        const next = Object.assign({}, collapsedGroups)
        next[path] = !next[path]
        collapsedGroups = next
    }
    function setAllCollapsed(collapsed) {
        const next = {}
        if (collapsed) {
            for (let i = 0; i < controller.issueGroups.length; ++i) {
                const group = controller.issueGroups[i]
                if (group.hasChildren && group.path) next[group.path] = true
            }
        }
        collapsedGroups = next
    }
    function applyFilters() { filters.apply() }
    function selectGroup(path) {
        selectedGroupPath = path
        applyFilters()
    }
    padding: 0
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        ManagementFilters {
            id: filters
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            Layout.topMargin: 10
            Layout.bottomMargin: 10
            controller: root.controller
            statuses: root.statusOptions
            onRequested: options => {
                issueList.resetting = true
                root.controller.filterIssues(options)
                if (!root.controller.searching) issueList.finishSearch()
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: palette.midlight }

        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Pane {
                SplitView.preferredWidth: Math.max(235, Math.min(282, root.width * 0.245))
                SplitView.minimumWidth: 235
                SplitView.maximumWidth: 400
                padding: 12
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: "分组"; font.pixelSize: 16; font.bold: true; Layout.fillWidth: true }
                        QuietButton { text: "展开"; onClicked: root.setAllCollapsed(false) }
                        QuietButton { text: "折叠"; onClicked: root.setAllCollapsed(true) }
                    }
                    TextField {
                        id: groupSearch
                        Layout.fillWidth: true
                        placeholderText: "查找分组"
                        Accessible.name: "查找分组"
                        Keys.onEscapePressed: clear()
                        onTextChanged: groupList.positionViewAtBeginning()
                    }
                    Label {
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        text: root.draggedGroupLabel
                            ? "正在移动“" + root.draggedGroupLabel
                              + "”· 蓝线排序，高亮区移入"
                            : "按住 ⋮⋮ 拖动：上下边缘排序，中部移为子分组"
                        wrapMode: Text.Wrap
                        color: root.draggedGroupLabel ? palette.highlight : root.muted
                        font.pixelSize: 12
                    }
                    ListView {
                        id: groupList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 0
                        model: root.controller.issueGroups
                        delegate: Rectangle {
                            id: groupRow
                            objectName: "groupRow"
                            required property var modelData
                            property string groupPath: modelData.path
                            property string dropPlacement: "child"
                            readonly property bool invalidDropTarget:
                                root.draggedGroupPath !== "" &&
                                (groupPath === root.draggedGroupPath ||
                                 groupPath.startsWith(root.draggedGroupPath + "/") ||
                                 groupPath === "__default__")
                            readonly property bool usesMovableDragProxy:
                                groupDragArea.drag.target === groupDragProxy
                            width: groupList.width
                            height: root.groupVisible(modelData.path) ? 44 : 0
                            visible: height > 0
                            radius: 8
                            color: root.selectedGroupPath === modelData.path
                                ? palette.highlight
                                : (groupDrop.containsDrag && dropPlacement === "child"
                                    ? Qt.rgba(palette.highlight.r, palette.highlight.g,
                                              palette.highlight.b, 0.08)
                                    : "transparent")
                            border.width: groupDrop.containsDrag && dropPlacement === "child" ? 1 : 0
                            border.color: palette.highlight
                            opacity: groupDragArea.drag.active ? 0.55 : 1

                            Item {
                                id: groupDragProxy
                                width: Math.min(190, Math.max(120, groupRow.width - 36))
                                height: 34
                                x: groupRow.width / 2
                                y: groupRow.height / 2
                                visible: groupDragArea.drag.active
                                z: 20
                                Drag.active: groupDragArea.drag.active
                                Drag.source: groupRow
                                Drag.keys: ["issuetrace-group"]
                                Drag.supportedActions: Qt.MoveAction
                                Drag.hotSpot.x: width / 2
                                Drag.hotSpot.y: height / 2
                                Rectangle {
                                    anchors.fill: parent
                                    radius: 8
                                    color: palette.base
                                    border.width: 1
                                    border.color: palette.highlight
                                }
                                Label {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    text: "⋮⋮  " + groupRow.modelData.label
                                    color: palette.text
                                    verticalAlignment: Text.AlignVCenter
                                    elide: Text.ElideRight
                                }
                            }

                            DropArea {
                                id: groupDrop
                                anchors.fill: parent
                                enabled: !groupRow.invalidDropTarget
                                keys: ["issuetrace-group"]
                                onPositionChanged: function(drag) {
                                    root.groupDragListY = groupRow.mapToItem(
                                        groupList, drag.x, drag.y).y
                                    if (!groupRow.groupPath) groupRow.dropPlacement = "root"
                                    else if (drag.y < height * 0.28) groupRow.dropPlacement = "before"
                                    else if (drag.y > height * 0.72) groupRow.dropPlacement = "after"
                                    else groupRow.dropPlacement = "child"
                                }
                                onExited: groupRow.dropPlacement = "child"
                                onDropped: function(drop) {
                                    const source = drop.source ? drop.source.groupPath : ""
                                    if (source && source !== groupRow.groupPath &&
                                            root.controller.moveIssueGroup(
                                                source, groupRow.groupPath,
                                                groupRow.dropPlacement))
                                        drop.acceptProposedAction()
                                    groupRow.dropPlacement = "child"
                                }
                            }
                            Rectangle {
                                visible: groupDrop.containsDrag &&
                                         groupRow.dropPlacement === "before"
                                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                                anchors.leftMargin: 6; anchors.rightMargin: 6
                                height: 3; radius: 1; color: palette.highlight
                            }
                            Rectangle {
                                visible: groupDrop.containsDrag &&
                                         groupRow.dropPlacement === "after"
                                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                                anchors.leftMargin: 6; anchors.rightMargin: 6
                                height: 3; radius: 1; color: palette.highlight
                            }
                            Label {
                                visible: groupDrop.containsDrag &&
                                         groupRow.dropPlacement === "child" &&
                                         groupRow.groupPath !== ""
                                anchors.right: parent.right
                                anchors.rightMargin: 9
                                anchors.verticalCenter: parent.verticalCenter
                                text: "移入"
                                font.pixelSize: 12
                                font.bold: true
                                color: palette.highlight
                                z: 3
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: root.selectGroup(groupRow.modelData.path)
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8 + Number(groupRow.modelData.depth || 0) * 18
                                anchors.rightMargin: 10
                                spacing: 6
                                Item {
                                    Layout.preferredWidth: 22
                                    Layout.preferredHeight: 22
                                    ToolButton {
                                        anchors.centerIn: parent
                                        width: 22; height: 22
                                        visible: groupRow.modelData.hasChildren
                                        text: root.collapsedGroups[groupRow.modelData.path] ? "▸" : "▾"
                                        onClicked: root.toggleGroup(groupRow.modelData.path)
                                    }
                                }
                                Item {
                                    Layout.preferredWidth: 28
                                    Layout.preferredHeight: 30
                                    Rectangle {
                                        anchors.fill: parent
                                        radius: 6
                                        visible: groupRow.modelData.draggable
                                        color: groupDragArea.pressed || groupDragArea.containsMouse
                                            ? palette.alternateBase : "transparent"
                                        border.width: groupDragArea.containsMouse ? 1 : 0
                                        border.color: palette.midlight
                                    }
                                    Label {
                                        anchors.centerIn: parent
                                        visible: groupRow.modelData.draggable
                                        text: "⋮⋮"
                                        font.pixelSize: 16
                                        color: root.selectedGroupPath === groupRow.modelData.path
                                            ? palette.highlightedText : root.muted
                                        ToolTip.visible: groupDragArea.drag.active
                                        ToolTip.text: "拖动分组"
                                    }
                                    MouseArea {
                                        id: groupDragArea
                                        objectName: "groupDragHandle"
                                        anchors.fill: parent
                                        enabled: groupRow.modelData.draggable
                                        hoverEnabled: true
                                        cursorShape: Qt.OpenHandCursor
                                        drag.target: groupDragProxy
                                        drag.axis: Drag.XAndYAxis
                                        onPressed: function(mouse) {
                                            const point = mapToItem(
                                                groupRow, mouse.x, mouse.y)
                                            groupDragProxy.x = point.x - groupDragProxy.width / 2
                                            groupDragProxy.y = point.y - groupDragProxy.height / 2
                                            root.draggedGroupPath = groupRow.groupPath
                                            root.draggedGroupLabel = groupRow.modelData.label
                                            root.activeGroupDragProxy = groupDragProxy
                                            cursorShape = Qt.ClosedHandCursor
                                        }
                                        onReleased: {
                                            cursorShape = Qt.OpenHandCursor
                                            // A successful drop refreshes the model and can destroy
                                            // this delegate synchronously, so submitting the drop must
                                            // be the final operation in this handler.
                                            Qt.callLater(function() {
                                                root.draggedGroupPath = ""
                                                root.draggedGroupLabel = ""
                                                root.groupDragListY = -1
                                                root.activeGroupDragProxy = null
                                            })
                                            groupDragProxy.Drag.drop()
                                        }
                                        onCanceled: {
                                            groupDragProxy.Drag.cancel()
                                            groupDragProxy.x = groupRow.width / 2
                                            groupDragProxy.y = groupRow.height / 2
                                            root.draggedGroupPath = ""
                                            root.draggedGroupLabel = ""
                                            root.groupDragListY = -1
                                            root.activeGroupDragProxy = null
                                            cursorShape = Qt.OpenHandCursor
                                        }
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    textFormat: Text.PlainText
                                    text: groupRow.modelData.label
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                    color: root.selectedGroupPath === groupRow.modelData.path
                                        ? palette.highlightedText : palette.text
                                }
                                Label {
                                    text: groupRow.modelData.count
                                    font.pixelSize: 12
                                    color: root.selectedGroupPath === groupRow.modelData.path
                                        ? palette.highlightedText : root.muted
                                }
                            }
                        }
                    }
                }
            }

            Pane {
                SplitView.fillWidth: true
                SplitView.minimumWidth: 540
                padding: 14
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 9
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            objectName: "managementEventHeading"
                            text: "事件"
                            font.pixelSize: 17
                            font.bold: true
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: " / " + root.selectedGroupLabel()
                            textFormat: Text.PlainText
                            elide: Text.ElideMiddle
                        }
                        Label { text: root.controller.searching ? "检索中…" : issueList.count + " 个结果"; color: root.muted }
                        QuietButton {
                            objectName: "exportHtmlReportButton"
                            text: "导出报告"
                            enabled: !root.controller.searching && !filters.pending && !filters.invalidDuration && issueList.count > 0
                            onClicked: reportOptions.open()
                        }
                        QuietButton {
                            text: root.compact ? "详细视图" : "紧凑视图"
                            onClicked: root.compact = !root.compact
                        }
                        Label { text: "排序" }
                        ComboBox {
                            id: sortFilter
                            model: [{value:"updated_desc",label:"最后修改时间"},
                                {value:"updated_asc",label:"最早更新"},
                                {value:"created_desc",label:"创建时间"},
                                {value:"priority_desc",label:"优先级"},
                                {value:"title_asc",label:"事件名称"},
                                {value:"tracked_desc",label:"事件处理时间"}]
                            textRole: "label"; valueRole: "value"
                            currentIndex: Math.max(0, model.findIndex(o => o.value === filters.sort))
                            onActivated: { filters.sort = currentValue; root.applyFilters() }
                        }
                    }
                    ListView {
                        id: issueList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: root.compact ? 4 : 8
                        ScrollBar.vertical: ScrollBar {}
                        property bool resetting: false
                        model: root.controller.managementModel
                        property string anchorId: ""
                        property real anchorOffset: 0
                        function finishSearch() {
                            resetting = false
                            positionViewAtBeginning()
                        }
                        function rememberAnchor() {
                            let index = indexAt(1, contentY + 1)
                            if (index < 0) index = indexAt(1, contentY + spacing + 1)
                            const item = itemAtIndex(index)
                            anchorId = item && !resetting && contentY > originY + 1 ? item.issue.id : ""
                            anchorOffset = item ? contentY - item.y : 0
                        }
                        function restoreAnchor() {
                            if (!anchorId) return
                            const found = root.controller.issues.findIndex(r => r.id === anchorId)
                            if (found < 0) return
                            forceLayout()
                            positionViewAtIndex(found, ListView.Beginning)
                            const restored = itemAtIndex(found)
                            if (restored) {
                                contentY = restored.y + Math.min(anchorOffset, restored.height - 1)
                                returnToBounds()
                            }
                        }
                        delegate: Rectangle {
                            id: issueCard
                            required property var issue
                            required property int index
                            readonly property bool expanded: root.expandedId === issue.id
                            readonly property bool selected:
                                root.selectedIssueId === issue.id
                            width: issueList.width - 12
                            height: cardContent.implicitHeight + 22
                            color: selected
                                ? Qt.rgba(palette.highlight.r, palette.highlight.g,
                                          palette.highlight.b, 0.08)
                                : cardMouse.containsMouse ? palette.alternateBase : palette.base
                            border.color: selected ? palette.highlight : palette.midlight
                            border.width: 1
                            radius: 8

                            Rectangle {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.margins: 5
                                width: 3
                                radius: 2
                                color: root.priorityColor(issueCard.issue.priority)
                            }
                            MouseArea {
                                id: cardMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.issueRequested(issueCard.issue.id)
                            }
                            ColumnLayout {
                                id: cardContent
                                anchors.fill: parent
                                anchors.leftMargin: 18
                                anchors.rightMargin: 12
                                anchors.topMargin: 8
                                anchors.bottomMargin: 8
                                spacing: 6
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        textFormat: root.keywords.length ? Text.StyledText : Text.PlainText
                                        text: (issueCard.issue.relayEventId ? "团队 #" + issueCard.issue.relayEventId + "  " : "") +
                                            (root.keywords.length ? root.highlight(issueCard.issue.title) : issueCard.issue.title)
                                        ToolTip.visible: cardMouse.containsMouse && truncated
                                        ToolTip.delay: 500
                                        ToolTip.text: issueCard.issue.title
                                        font.bold: true
                                        font.pixelSize: 16
                                        elide: Text.ElideRight
                                    }
                                    Rectangle {
                                        property color tone: root.priorityColor(issueCard.issue.priority)
                                        Layout.preferredWidth: priorityText.implicitWidth + 16
                                        Layout.preferredHeight: 25
                                        radius: 12
                                        color: Qt.rgba(tone.r, tone.g, tone.b, 0.12)
                                        Label {
                                            id: priorityText
                                            anchors.centerIn: parent
                                            text: root.priorityLabel(issueCard.issue.priority)
                                            color: parent.tone
                                            font.pixelSize: 12
                                            font.bold: issueCard.issue.priority === "urgent"
                                        }
                                    }
                                    Rectangle {
                                        property color tone: root.statusColor(issueCard.issue.status)
                                        Layout.preferredWidth: statusText.implicitWidth + 18
                                        Layout.preferredHeight: 25
                                        radius: 12
                                        color: Qt.rgba(tone.r, tone.g, tone.b, 0.12)
                                        Label {
                                            id: statusText
                                            anchors.centerIn: parent
                                            text: root.statusLabel(issueCard.issue.status)
                                            color: parent.tone
                                            font.pixelSize: 12
                                            font.bold: true
                                        }
                                    }
                                    QuietButton {
                                        objectName: "toggleEventPreview"
                                        text: issueCard.expanded ? "收起" : "展开"
                                        Accessible.name: text + "事件预览"
                                        Layout.preferredHeight: 28
                                        onClicked: {
                                            root.togglePreview(issueCard.issue.id)
                                            if (issueCard.expanded)
                                                Qt.callLater(() => issueList.positionViewAtIndex(issueCard.index, ListView.Contain))
                                        }
                                    }
                                    QuietButton {
                                        text: "编辑"
                                        Layout.preferredHeight: 28
                                        onClicked: root.editIssueRequested(issueCard.issue.id)
                                        ToolTip.visible: hovered
                                        ToolTip.text: "编辑事件信息"
                                    }
                                    QuietButton {
                                        objectName: "managementDeleteIssueButton"
                                        text: "删除"
                                        Layout.preferredHeight: 28
                                        onClicked: root.deleteIssueRequested(
                                            issueCard.issue.id, issueCard.issue.title)
                                        ToolTip.visible: hovered
                                        ToolTip.text: "删除事件"
                                    }
                                }
                                Label {
                                    id: searchMatch
                                    readonly property string snippet: root.excerpt(issueCard.issue)
                                    visible: !!snippet
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    textFormat: Text.StyledText
                                    text: root.highlight(snippet)
                                    color: root.muted
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                                Label {
                                    objectName: "managementConclusionPreview"
                                    readonly property string summary: (issueCard.issue.conclusion || "").trim()
                                    visible: !!summary && !searchMatch.snippet.startsWith("结论 · ")
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    textFormat: Text.PlainText
                                    text: visible ? "结论 · " + summary.slice(0, 160).replace(/\s+/g, " ") +
                                                    (summary.length > 160 ? "…" : "") : ""
                                    color: root.muted
                                    font.pixelSize: 13
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                                Flow {
                                    visible: !root.compact
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: [
                                            {label: "分组", value: issueCard.issue.groupDisplay || "默认分组"},
                                            {label: "服务", value: issueCard.issue.service || ""},
                                            {label: "版本", value: issueCard.issue.version || ""},
                                            {label: "跟踪单", value: issueCard.issue.ticket || ""}
                                        ]
                                        delegate: Label {
                                            required property var modelData
                                            visible: modelData.value.length > 0
                                            width: Math.min(implicitWidth, issueCard.width - 40)
                                            height: 21
                                            rightPadding: 8
                                            textFormat: Text.PlainText
                                            text: modelData.label + "  " + modelData.value
                                            color: root.muted
                                            font.pixelSize: 12
                                            verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                                Flow {
                                    visible: !root.compact && !!issueCard.issue.tags
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: root.tagsFor(issueCard.issue.tags)
                                        delegate: Rectangle {
                                            required property string modelData
                                            readonly property bool selected: root.tagSelected(modelData)
                                            width: Math.min(tagText.implicitWidth + 18, issueCard.width - 42)
                                            height: 25
                                            radius: 12
                                            color: selected
                                                ? Qt.rgba(palette.highlight.r, palette.highlight.g,
                                                          palette.highlight.b, 0.16)
                                                : Qt.alpha(root.muted, 0.09)
                                            border.width: selected ? 1 : 0
                                            border.color: root.accent
                                            Label {
                                                id: tagText
                                                anchors.centerIn: parent
                                                width: parent.width - 18
                                                elide: Text.ElideRight
                                                textFormat: Text.PlainText
                                                text: "#" + modelData
                                                color: selected ? root.accent : root.muted
                                                font.pixelSize: 12
                                            }
                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: root.toggleTag(modelData)
                                            }
                                        }
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        elide: Text.ElideRight
                                        textFormat: Text.PlainText
                                        text: (issueCard.issue.assignee || "未分配") +
                                            (issueCard.issue.reporter ? "  ·  提出 " + issueCard.issue.reporter : "")
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        text: (issueCard.issue.timerRunning ? "计时中  " : "处理  ") + root.durationLabel(
                                                  issueCard.issue.trackedTotalMilliseconds)
                                        color: root.muted
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        text: "更新于  " + issueCard.issue.updatedAt
                                        color: root.muted
                                        font.pixelSize: 12
                                    }
                                }
                                Loader {
                                    active: issueCard.expanded
                                    visible: active
                                    Layout.fillWidth: true
                                    sourceComponent: ColumnLayout {
                                        spacing: 7
                                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: palette.midlight }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { text: "处理时间线"; font.bold: true }
                                            Label { text: "最近 5 条"; color: root.muted }
                                            Item { Layout.fillWidth: true }
                                            CheckBox {
                                                text: "只看进展"
                                                checked: root.progressOnly
                                                onToggled: { root.progressOnly = checked; root.loadPreview() }
                                            }
                                            QuietButton {
                                                text: "写进展"
                                                ToolTip.visible: hovered
                                                ToolTip.text: "Ctrl/⌘ + Shift + J · 保留已有草稿"
                                                onClicked: root.progressRequested(issueCard.issue.id)
                                            }
                                            QuietButton {
                                                text: "进入记录"
                                                onClicked: root.issueRequested(issueCard.issue.id)
                                            }
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            color: root.muted
                                            text: "创建于 " + issueCard.issue.createdAt + "    ·    当前状态 " +
                                                issueCard.issue.statusDurationText + "    ·    累计处理 " +
                                                root.durationLabel(issueCard.issue.trackedTotalMilliseconds)
                                            wrapMode: Text.Wrap
                                        }
                                        Label {
                                            visible: !root.preview.length
                                            text: root.progressOnly ? "还没有进展，取消勾选可查看其他记录" : "还没有处理记录"
                                            color: root.muted
                                        }
                                        Repeater {
                                            model: root.preview
                                            delegate: RowLayout {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                Layout.bottomMargin: 3
                                                spacing: 10
                                                Label {
                                                    text: modelData.time
                                                    Layout.alignment: Qt.AlignTop
                                                    font.pixelSize: 12
                                                    color: root.muted
                                                }
                                                Label {
                                                    text: modelData.type === "progress" ? "进展" :
                                                          modelData.type === "conclusion" ? "结论" : "记录"
                                                    Layout.alignment: Qt.AlignTop
                                                    color: root.accent
                                                    font.bold: true
                                                }
                                                Label {
                                                    Layout.fillWidth: true
                                                    Layout.minimumWidth: 0
                                                    textFormat: Text.PlainText
                                                    text: modelData.content.trim() || "附件记录"
                                                    wrapMode: Text.Wrap
                                                    maximumLineCount: 2
                                                    elide: Text.ElideRight
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        ColumnLayout {
                            anchors.centerIn: parent
                            visible: !root.controller.searching && issueList.count === 0
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: filters.invalidDuration ? "请检查处理时长范围" : "没有匹配的事件"
                                font.pixelSize: 16
                                font.bold: true
                            }
                            Label { text: "可减少关键词、移除筛选条件或切换分组" }
                            QuietButton {
                                Layout.alignment: Qt.AlignHCenter
                                text: "查看全部事件"
                                onClicked: filters.clearAll()
                            }
                        }
                    }
                }
            }
        }
    }

    Connections {
        target: root.controller
        function onSearchingChanged() {
            if (!root.controller.searching && issueList.resetting) issueList.finishSearch()
        }
        function onIssuesAboutToChange() { issueList.rememberAnchor() }
        function onIssuesChanged() {
            issueList.restoreAnchor()
            if (!root.expandedId) return
            if (!root.controller.issues.some(item => item.id === root.expandedId)) root.expandedId = ""
            root.loadPreview()
        }
        function onWorkspacePathChanged() {
            root.returnToId = ""
            root.expandedId = ""
            root.preview = []
            root.collapsedGroups = {}
            filters.sort = "updated_desc"
            filters.compact = false
            groupSearch.clear()
            filters.clearAll()
            Qt.callLater(filters.loadStartupView)
        }
        function onIssueGroupMoved(sourcePath, destinationPath) {
            const matches = path => path === sourcePath || path.startsWith(sourcePath + "/")
            if (filters.views.some(v => matches(v.filters.group || ""))) {
                filters.persist(filters.views.map(v => {
                    const path = v.filters.group || ""
                    if (!matches(path)) return v
                    return {name: v.name, startup: v.startup, filters: Object.assign({}, v.filters,
                        {group: destinationPath + path.slice(sourcePath.length)})}
                }))
            }
            if (matches(root.selectedGroupPath)) {
                root.selectedGroupPath = destinationPath
                    + root.selectedGroupPath.substring(sourcePath.length)
                root.applyFilters()
            }
        }
    }
}
