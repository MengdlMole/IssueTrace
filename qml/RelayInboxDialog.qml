pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    objectName: "relayInboxDialog"
    required property var client
    required property var controller
    signal openLocal(string issueId)
    property bool returnActive: false
    property bool polling: false
    property int pages: 0
    property var readVersions: ({})
    property var versions: []
    readonly property int unread: versions.filter(item => (readVersions[item.id] ?? -1) < item.revision).length
    property int total: -1
    property string checkedAt: ""
    property bool incomplete: false
    readonly property string badgeText: "团队待办" + (total < 0 ? "" : " " + total) +
        (unread ? " · 未读 " + unread : "") + (incomplete ? " *" : "")
    readonly property string badgeHint: (checkedAt ? "上次汇总 " + checkedAt : "查看团队待办") +
        (incomplete ? " · 数据不完整或刷新失败，请打开核对" : "")
    function updateBadge() {
        total = tasks.length
        versions = tasks.map(row => ({id: row.id, revision: row.revision}))
    }
    function markRead(items) {
        const next = Object.assign({}, readVersions)
        for (const item of items)
            next[item.id] = Math.max(next[item.id] ?? -1, item.revision)
        readVersions = next
    }
    function stopPoll() {
        if (!polling) return
        polling = false
        clearSession()
    }
    Timer {
        interval: 300000
        repeat: true
        running: !!root.client.sessionLabel && !root.visible && !root.returnActive
        onTriggered: root.startPoll()
    }
    function startPoll() {
        if (busy || polling || visible || returnActive || !client.sessionLabel) return
        polling = true
        refresh(false)
    }
    Connections {
        target: root.client
        function onSessionChanged() {
            root.total = -1
            root.versions = []
            root.incomplete = false
            root.checkedAt = ""
            root.readVersions = ({})
            if (root.polling) {
                root.polling = false
                root.pending = root.appending = root.fetchingIncoming = false
                root.staged.clear()
                root.rows = []
                root.actor = root.instance = root.coverage = ""
            }
        }
    }
    property string actor: ""
    property string instance: ""
    property string message: ""
    property bool pending: false
    property bool more: false
    property bool appending: false
    property var rows: []
    property var staged: new Map()
    function publishPages() {
        const result = []
        staged.forEach(row => result.push(row))
        staged.clear()
        clockTime = now = Date.now() / 1000
        rows = result
    }
    property string view: "tasks"
    property bool fetchingIncoming: false
    property string coverage: ""
    property string filter: "all"
    property double now: Date.now() / 1000
    property double clockTime: now
    Timer {
        interval: 30000
        running: root.visible && !!root.actor
        repeat: true
        onTriggered: {
            const time = Date.now() / 1000
            // Keep the user's scroll position while only the countdown text changes.
            if (root.view === "tasks" && !root.busy && root.summary.nextChange &&
                    time >= root.summary.nextChange) {
                root.now = time
                root.updateBadge()
            }
            root.clockTime = time
        }
    }
    readonly property var summary: view === "tasks" ? controller.teamTasks(rows, Math.floor(now)) : ({items: []})
    readonly property var tasks: summary.items
    readonly property var displayed: view !== "tasks" ? rows : filter === "all" ? tasks :
        tasks.filter(row => row[filter])
    function dueText(row, at) {
        function describe(label, deadline, overdue) {
            if (!deadline && !overdue) return ""
            const remaining = Math.ceil((deadline - at) / 60)
            return label + (overdue || remaining <= 0 ? "已逾期" : remaining <= 30 ?
                "还剩 " + remaining + " 分钟" : "期限 " + Qt.formatDateTime(new Date(deadline * 1000), "MM-dd HH:mm"))
        }
        if (!row.mine) return describe("接手", row.offer?.dueAt, false)
        const checkpoint = describe("更新", row.nextCheckpointAt, row.checkpointOverdue)
        const handoff = describe("移交", row.offer?.dueAt, row.handoffOverdue)
        return (row.handoffOverdue || (row.offer && row.offer.dueAt < row.nextCheckpointAt) ?
                [handoff, checkpoint] : [checkpoint, handoff]).filter(Boolean).join(" · ")
    }
    property var chosen: null
    property string openedId: ""
    property bool taking: false
    property bool received: false
    readonly property bool importing: controller.materialJobActive
    readonly property bool busy: pending || importing
    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(740, (Overlay.overlay?.width || 780) - 32)
    height: Math.min(560, (Overlay.overlay?.height || 600) - 32)
    title: "Relay 收件箱" + (actor ? " · " + actor : "")
    closePolicy: (importing || taking) ? Popup.NoAutoClose : Popup.CloseOnEscape
    property var linkedIssue: null
    function openLinked(issue) {
        linkedIssue = issue
        open()
    }
    function requestView() {
        pending = true
        if (linkedIssue) client.history(Number(linkedIssue.relayEventId), linkedIssue.relayInstance)
        else refresh(false)
    }
    onAboutToShow: stopPoll()
    onOpened: if (client.sessionLabel) requestView()
    onAboutToHide: {
        linkedIssue = null
        clearSession()
    }

    function clearSession() {
        confirmTake.close()
        historyDialog.close()
        chosen = null
        taking = received = false
        openedId = ""
        view = "tasks"
        filter = "all"
        coverage = ""
        fetchingIncoming = false
        staged.clear()
        client.endOperation()
        connection.clear()
        actor = instance = message = ""
        more = pending = appending = false
        rows = []
    }
    function switchView(next) {
        if (busy || view === next) return
        view = next
        rows = []
        openedId = message = ""
        filter = "all"
        refresh(false)
    }
    function refresh(append) {
        openedId = message = coverage = ""
        pending = true
        fetchingIncoming = false
        pages = 0
        staged.clear()
        appending = append
        if (append) client.list(true)
        else {
            rows = []
            more = false
            client.selectView(view === "tasks" ? "mine" : view)
        }
    }
    function fail(reason) {
        if (polling || (pending && view === "tasks" && !linkedIssue)) incomplete = true
        if (polling) {
            stopPoll()
            return
        }
        if (staged.size) {
            publishPages()
            coverage += " 部分分页加载失败，请刷新。"
        }
        if (fetchingIncoming) {
            coverage += " 待接手加载失败，请刷新。"
            fetchingIncoming = false
        }
        pending = taking = false
        if (linkedIssue && historyDialog.visible) {
            historyDialog.feedback = reason
            return
        }
        message = received ? "已接手，本地导入未完成。请在“我处理中”更新材料。" + reason : reason
        received = false
    }

    Dialog {
        id: historyDialog
        anchors.centerIn: Overlay.overlay
        modal: true
        width: root.width - 32
        height: root.height - 32
        objectName: "linkedHistoryDialog"
        title: "团队记录"
        property double revision: -1
        property bool authorized: false
        property string feedback: ""
        readonly property double localVersion: root.linkedIssue?.relayRevision ?? -1
        readonly property bool canUpdate: !!root.linkedIssue && authorized && revision > localVersion
        closePolicy: root.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
        footer: RowLayout {
            Label {
                Layout.fillWidth: true
                Layout.leftMargin: 10
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                text: !root.linkedIssue ? "" : root.busy ? (root.importing ? "正在导入材料…" : "正在请求团队数据…") :
                      historyDialog.feedback || ("本地 r" + historyDialog.localVersion + " · 团队 r" +
                      historyDialog.revision + (historyDialog.localVersion === historyDialog.revision ?
                      " · 已同步" : historyDialog.localVersion > historyDialog.revision ?
                      " · 本地版本较新，请核对来源" : historyDialog.authorized ?
                      " · 可更新，保留个人记录" : " · 当前身份无权下载"))
            }
            Button {
                visible: !!root.linkedIssue
                enabled: !root.busy
                text: "刷新"
                onClicked: root.requestView()
            }
            Button {
                objectName: "updateLinkedMaterial"
                visible: historyDialog.canUpdate
                enabled: !root.busy
                text: "更新材料"
                onClicked: {
                    root.pending = true
                    root.client.download(Number(root.linkedIssue.relayEventId), historyDialog.revision)
                }
            }
            Button { text: "关闭"; enabled: !root.busy; onClicked: historyDialog.close() }
        }
        onClosed: {
            historyText.clear()
            if (root.linkedIssue && root.visible) root.close()
        }
        function stamp(value) {
            return Qt.formatDateTime(new Date(value * 1000), "yyyy-MM-dd HH:mm:ss")
        }
        function showEvent(event) {
            revision = event.revision
            authorized = event.canDownload === true
            feedback = ""
            const status = ({queued:"待认领", inProgress:"处理中", completed:"已完成"})[event.status] || event.status
            const lines = ["#" + event.id + "  " + event.title + "  ·  r" + event.revision,
                           status + " · 当前处理人 " + (event.owner || "无"),
                           ...(event.offer ? ["待接手人 " + event.offer.recipient] : []),
                           stamp(event.createdAt) + "  " + event.reporter + " 提交",
                           event.description || "暂无描述", "", "处理环节"]
            if (!event.stages.length) lines.push("尚未认领")
            for (const stage of event.stages) {
                lines.push(stage.owner + "  ·  实际耗时 " + stage.effortMinutes + " 分钟",
                           stamp(stage.startedAt) + " → " + (stage.endedAt ? stamp(stage.endedAt) : "至今"))
            }
            lines.push("", "团队流水（最新在前）")
            const labels = {claim:"认领", propose:"邀请接手", accept:"接受移交", cancelOffer:"撤销邀请",
                            checkpoint:"调整更新期限", effort:"更新工时", progress:"进展", attachment:"上传材料",
                            classify:"调整分类", "return":"退回公共池", complete:"结案"}
            for (let i = event.history.length - 1; i >= 0; --i) {
                const row = event.history[i]
                const detail = row.text || row.name || row.recipient || row.group || row.queue ||
                    (row.minutes !== undefined ? row.minutes + " 分钟" : "")
                lines.push("", stamp(row.at) + "  " + row.actor + "  ·  " + (labels[row.type] || row.type))
                if (detail) lines.push(detail)
            }
            historyText.text = lines.join("\n")
            historyText.cursorPosition = 0
            if (!visible) open()
        }
        contentItem: ScrollView {
            TextArea {
                id: historyText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
            }
        }
    }
    Dialog {
        id: confirmTake
        anchors.centerIn: Overlay.overlay
        modal: true
        width: Math.min(510, root.width - 24)
        title: root.chosen?.incoming ? "确认接受移交" : "确认认领"
        closePolicy: Popup.CloseOnEscape
        onOpened: deadline.text = "120"
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                text: root.chosen ? "#" + root.chosen.id + "  " + root.chosen.title : ""
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 110
                TextArea {
                    textFormat: TextEdit.PlainText
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    text: root.chosen?.progress || "暂无进展"
                }
            }
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                text: "处理人将变为 " + root.actor + "，随后自动导入材料。"
            }
            RowLayout {
                Label { text: "下次更新期限（1–43200 分钟）" }
                TextField {
                    id: deadline
                    Layout.fillWidth: true
                    validator: RegularExpressionValidator { regularExpression: /[1-9][0-9]{0,4}/ }
                }
            }
            CheckBox { id: openAfterTake; checked: true; text: "导入后直接打开事件" }
            RowLayout {
                Item { Layout.fillWidth: true }
                Button { text: "取消"; onClicked: confirmTake.close() }
                Button {
                    text: root.chosen?.incoming ? "接受并导入" : "认领并导入"
                    enabled: !root.busy && deadline.acceptableInput && Number(deadline.text) <= 43200
                    onClicked: {
                        confirmTake.close()
                        root.pending = root.taking = true
                        root.openedId = root.message = ""
                        root.client.take(root.chosen.id, root.chosen.revision, Number(deadline.text))
                    }
                }
            }
        }
    }
    Connections {
        target: root.client
        enabled: root.visible || root.polling
        function onAuthenticated() { root.requestView() }
        function onExpired() {
            const alreadyTaken = root.received
            root.clearSession()
            root.received = alreadyTaken
        }
        function onFailed(reason) { root.fail(reason) }
        function onHistoryReady(event) {
            root.pending = false
            root.markRead([event])
            historyDialog.showEvent(event)
        }
        function onTaken(id, revision) {
            root.received = true
            root.rows = root.rows.filter(row => row.id !== id)
            if (root.view === "tasks") root.updateBadge()
            root.client.download(id, revision)
        }
        function onPage(source, user, items, hasMore) {
            root.instance = source
            root.actor = user
            const mode = root.fetchingIncoming ? "incoming" : root.view === "tasks" ? "mine" : root.view
            const page = root.controller.resolveTeamRows(source, items, mode)
            if (page.length !== items.length) return root.fail("读取本地关联失败，请刷新重试。")
            if (!root.staged.size && (root.appending || root.fetchingIncoming))
                root.rows.forEach(row => root.staged.set(row.id, row))
            for (const row of page) {
                const old = root.staged.get(row.id)
                if (!old || old.revision <= row.revision) root.staged.set(row.id, row)
            }
            if (root.view === "tasks") {
                root.pages++
                if (hasMore && root.pages < 50) {
                    root.appending = true
                    root.client.list(true)
                    return
                }
                root.appending = false
                if (hasMore) root.coverage += root.fetchingIncoming ? " 待我接手还有更多。" : " 我处理中还有更多。"
                if (!root.fetchingIncoming && root.client.supportsIncoming()) {
                    root.pages = 0
                    root.fetchingIncoming = true
                    root.client.selectView("incoming")
                    return
                }
                if (!root.fetchingIncoming) root.coverage += " 当前服务不支持待接手。"
                root.fetchingIncoming = false
                root.pending = false
                root.publishPages()
                root.incomplete = !!root.coverage
                root.checkedAt = Qt.formatDateTime(new Date(), "MM-dd HH:mm")
                root.updateBadge()
                if (root.polling) {
                    root.stopPoll()
                    return
                }
                list.positionViewAtBeginning()
                return
            }
            root.publishPages()
            root.more = hasMore
            root.pending = false
            if (!root.appending) list.positionViewAtBeginning()
            root.message = root.rows.length ? "" : root.view === "available" ? "暂无可认领事件" :
                root.view === "incoming" ? "暂无待接受的邀请" : "当前没有由你处理的事件"
        }
    }
    Connections {
        target: root.controller
        function onRelayImportFinished(issueId) {
            if (!root.visible) return
            if (root.linkedIssue && historyDialog.visible) {
                root.pending = false
                if (issueId !== root.linkedIssue.id) return
                root.linkedIssue = root.controller.selectedIssue
                historyDialog.feedback = "已更新本地材料至 r" + historyDialog.revision + "，个人记录已保留。"
                return
            }
            if (root.received) {
                root.pending = root.received = root.taking = false
                if (openAfterTake.checked) {
                    root.close()
                    root.openLocal(issueId)
                    return
                }
                root.openedId = issueId
                root.message = "已接手并导入 #" + root.chosen.id
                return
            }
            const position = list.contentY
            const refreshed = root.controller.resolveTeamRows(root.instance, root.rows, "refresh")
            if (refreshed.length !== root.rows.length) return root.fail("材料已导入，请刷新列表核对。")
            root.rows = refreshed
            if (root.view === "tasks") root.updateBadge()
            list.contentY = position
            root.pending = false
            root.message = "材料已导入，可继续导入或打开本地事件"
        }
        function onRelayImportFailed(reason) {
            if (!root.visible) return
            root.fail(reason)
        }
        function onWorkspacePathChanged() { if (root.visible) root.close() }
    }

    contentItem: ColumnLayout {
        spacing: 12
        ColumnLayout {
            visible: !root.actor
            enabled: !root.busy
            Layout.fillWidth: true
            Label { text: "连接团队 Relay，认领事件、接受移交或更新处理材料" }
            RelayConnectionFields {
                id: connection
                client: root.client
                Layout.fillWidth: true
            }
            Button {
                text: root.client.sessionLabel ? "重试" : "连接"
                enabled: connection.ready
                onClicked: {
                    root.pending = true
                    root.message = ""
                    if (root.client.sessionLabel) root.requestView()
                    else connection.login()
                }
            }
        }
        RowLayout {
            visible: !!root.actor
            Repeater {
                model: [{key: "tasks", label: "团队待办"}, {key: "mine", label: "我处理中"}, {key: "available", label: "待认领"},
                        {key: "incoming", label: "待我接手"}]
                delegate: Button {
                    required property var modelData
                    text: modelData.label
                    highlighted: root.view === modelData.key
                    enabled: !root.busy
                    onClicked: root.switchView(modelData.key)
                }
            }
            Label { Layout.fillWidth: true; text: root.view === "tasks" ? "" : "共加载 " + root.rows.length + " 件" }
            Button { text: "刷新"; enabled: !root.busy; onClicked: root.refresh(false) }
            Button { text: "断开"; enabled: !root.busy; onClicked: { root.client.logout(); root.clearSession() } }
        }
        RowLayout {
            visible: !!root.actor && root.view === "tasks"
            Repeater {
                model: [{key: "all", label: "全部"}, {key: "urgent", label: "逾期或 30 分钟内"},
                        {key: "incoming", label: "待接手"}, {key: "materials", label: "待导入或更新"},
                        {key: "draft", label: "有草稿"}]
                delegate: Button {
                    required property var modelData
                    readonly property string key: modelData.key
                    text: modelData.label + " " + (root.summary[key] || 0)
                    highlighted: root.filter === key
                    onClicked: { root.filter = key; list.positionViewAtBeginning() }
                }
            }
        }
        Label {
            visible: !!root.coverage
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: "仅汇总已加载事件。" + root.coverage
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.polling ? [] : root.displayed
            Label {
                anchors.centerIn: parent
                visible: !!root.actor && !root.busy && root.view === "tasks" && !list.count && !root.message
                text: root.filter === "all" ? "已加载事件中暂无待办，可切换到我处理中查看全部" : "此筛选下暂无待办"
            }
            enabled: !root.busy
            ScrollBar.vertical: ScrollBar {}
            delegate: RowLayout {
                required property var modelData
                readonly property var row: modelData
                readonly property bool current: row.localRevision >= row.revision
                width: list.width - 14
                height: 80
                ColumnLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        text: (root.view === "tasks" && root.unread && (root.readVersions[row.id] ?? -1) < row.revision ?
                               "未读 · " : "") + "#" + row.id + "  " + row.title
                        elide: Text.ElideRight
                    }
                    Label {
                        visible: !row.mine
                        Layout.fillWidth: true
                        opacity: 0.7
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        text: (row.offer ? "来自 " + row.offer.sender + " · " : "") +
                              (row.group || "") + "  " + (row.tags || []).join(" · ")
                    }
                    Label {
                        visible: row.mine
                        opacity: 0.7
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: row.deleted ? "已移入回收站，请先恢复本地事件" : row.error ? "本地关联读取失败" : "团队 r" + row.revision + "  ·  " +
                            (!row.localId ? "未导入" : row.localRevision > row.revision ? "列表已过期，请刷新" :
                             current ? "材料已同步" : "团队有更新（本地 r" + row.localRevision + "）")
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !!text
                        font.bold: !!row.urgent
                        elide: Text.ElideRight
                        text: [row.incoming ? "待接手" : "", root.dueText(row, root.clockTime),
                               row.draft ? row.draft + "草稿" : ""].filter(Boolean).join(" · ")
                    }
                }
                Button {
                    text: "团队记录"
                    onClicked: {
                        root.pending = true
                        root.message = ""
                        root.client.history(row.id)
                    }
                }
                Button {
                    visible: !row.mine
                    text: row.incoming ? "接受移交…" : "认领…"
                    onClicked: { root.chosen = row; confirmTake.open() }
                }
                Button {
                    visible: row.mine && !!row.localId && !row.deleted
                    text: "打开本地"
                    onClicked: {
                        const id = row.localId
                        root.close()
                        root.openLocal(id)
                    }
                }
                Button {
                    visible: row.mine && !current && !row.error && !row.deleted
                    text: row.localId ? "更新材料" : "导入材料"
                    onClicked: {
                        root.pending = true
                        root.message = ""
                        root.client.download(row.id, row.revision)
                    }
                }
            }
        }
        RowLayout {
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                text: root.importing ? "正在导入…" : root.pending ? "正在请求 Relay…" : root.message
            }
            Button {
                visible: !!root.openedId
                enabled: !root.busy
                text: "打开本地"
                onClicked: {
                    const local = root.openedId
                    root.close()
                    root.openLocal(local)
                }
            }
            Button {
                visible: !!root.actor && root.view === "tasks" && root.displayed.length > 0
                enabled: !root.busy
                text: "当前筛选标为已读"
                onClicked: root.markRead(root.displayed)
            }
            Button { visible: root.more; enabled: !root.busy; text: "加载更多"; onClicked: root.refresh(true) }
            Button { text: "关闭"; enabled: !root.importing && !root.taking; onClicked: root.close() }
        }
    }
}
