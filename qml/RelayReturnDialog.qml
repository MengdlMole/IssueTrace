pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtCore

Dialog {
    id: root
    objectName: "relayReturnDialog"
    required property var controller
    property var issue
    property string latest
    property int totalBytes: 0
    required property var client
    property string step: "edit"
    readonly property bool handoff: mode.currentIndex === 1
    readonly property bool closingEvent: mode.currentIndex === 2
    readonly property string operation: handoff ? "propose" : closingEvent ? "complete" : "progress"
    readonly property string bodyLabel: handoff ? "交接说明" : closingEvent ? "结案结论" : "团队进展"
    property string previewText: ""
    property bool pending: false
    property bool restoring: false
    function restoreText() {
        restoring = true
        progress.text = controller.returnDraft(issue.id, operation)
        restoring = false
    }
    function clearDraft() {
        controller.queueReturnDraft(issue.id, operation, "")
        const saved = controller.flushDrafts()
        refreshStatus()
        return saved
    }
    Settings { id: receipts; category: "deskRelayReceipts" }
    property string returnStatus: ""
    Component.onCompleted: refreshStatus()
    function refreshStatus() { returnStatus = statusFor(controller.selectedIssue) }
    function receiptKey(event) {
        return Qt.md5(JSON.stringify([controller.workspacePath, event.id]))
    }
    function statusFor(event) {
        if (!event?.relaySource) return ""
        const received = Number(receipts.value(receiptKey(event), 0))
        if (received > event.relayRevision)
            return "团队已接收 r" + received + " · 本地材料待更新"
        if (["progress", "propose", "complete"].some(op => controller.returnDraft(event.id, op).length)) return "有暂存文字 · 未提交"
        if (received) return "上次在线回传 r" + received
        return "本机无在线回传记录"
    }
    function keepDraft() {
        if (!controller.flushDrafts()) {
            message.text = "暂存失败，请检查工作区后重试。"
            return
        }
        refreshStatus()
        close()
    }
    signal updateRequested(var event)
    property bool needsUpdate: false
    property bool checkAfterClose: false
    onClosed: {
        if (checkAfterClose && issue) updateRequested(issue)
        checkAfterClose = false
    }
    property double submittedRevision: 0
    readonly property int bodyBytes: controller.returnTextBytes(progress.text)
    readonly property int bodyLimit: controller.returnTextLimit()
    readonly property bool valid: progress.text.trim().length > 0 && bodyBytes <= bodyLimit &&
                                  !progress.text.includes("\u0000") && totalBytes <= 10485760
                                  && (!minutes.text || minutes.acceptableInput)
    readonly property bool busy: pending || controller.materialJobActive
    title: "回传到 Relay · " + (issue?.relaySource || "")
    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(620, (Overlay.overlay?.width || 660) - 32)
    height: Math.min(600, (Overlay.overlay?.height || 640) - 32)
    closePolicy: Popup.NoAutoClose

    function clearSession() {
        connection.clear()
        previewText = ""
        recipient.model = []
        acknowledge.checked = false
        client.endOperation()
    }
    onAboutToHide: clearSession()

    function prepare(destination) {
        const ids = []
        for (let i = 0; i < files.count; ++i)
            if (files.get(i).included) ids.push(files.get(i).fileId)
        message.text = controller.prepareRelayReturn(issue.id, destination,
            progress.text, minutes.text, ids, issue.relayRevision)
    }
    function finishSync(error) {
        pending = false
        clearSession()
        const result = handoff ? "已发出邀请，待对方接受" : closingEvent ? "团队事件已结案" : "已提交到 Relay"
        needsUpdate = !!error
        message.text = result + " · r" + submittedRevision +
            (error ? "。本地材料未更新，请核对团队状态并更新材料，勿重复提交。\n" + error : "，已更新本地材料。")
    }
    Connections {
        target: root.client
        enabled: root.visible
        function onAuthenticated() {
            root.pending = false
            root.prepare("")
        }
        function onFailed(reason) {
            if (root.submittedRevision) return root.finishSync(reason)
            root.needsUpdate = true
            root.pending = false
            root.clearSession()
            root.step = "connect"
            message.text = reason
        }
        function onReturnPreview(info) {
            root.pending = false
            root.needsUpdate = false
            root.step = "review"
            recipient.model = info.members || []
            recipient.currentIndex = -1
            offerMinutes.text = "1440"
            acknowledge.checked = false
            message.text = root.handoff ? "交接说明将写入进展。对方接受前，你仍是处理人。" :
                root.closingEvent ? "结案将结束团队计时，个人事件状态保持不变。" +
                    (info.cancelRecipient ? "同时撤销发给 " + info.cancelRecipient + " 的邀请。" : "") :
                "确认后提交，并下载更新后的团队材料。"
            const lines = [info.server + " · " + info.actor, "#" + info.eventId + "  " + info.title,
                           "团队版本 r" + info.revision,
                           info.minutes === undefined ? "当前环节工时不变" :
                               "当前环节工时：" + info.previousMinutes + " → " + info.minutes + " 分钟",
                           "", "所选附件（" + info.attachments.length + "）"]
            for (const file of info.attachments)
                lines.push(file.name + " · " + file.size + " 字节")
            lines.push("", root.bodyLabel, info.progress)
            root.previewText = lines.join("\n")
        }
        function onSubmitted(id, revision) {
            root.step = "done"
            root.clearDraft()
            receipts.setValue(root.receiptKey(root.issue), revision)
            receipts.sync()
            root.refreshStatus()
            root.submittedRevision = revision
            message.text = "团队已接收，正在更新本地材料…"
            root.client.download(id, revision)
        }
    }

    function begin(requestedMode) {
        step = "edit"
        pending = false
        submittedRevision = 0
        needsUpdate = false
        issue = controller.selectedIssue
        latest = ""
        let last = -1
        files.clear()
        totalBytes = 0
        if (Number(receipts.value(receiptKey(issue), 0)) > issue.relayRevision) {
            step = "done"
            needsUpdate = true
            message.text = "团队已接收上次提交。请先核对团队状态并更新材料，避免重复回传。"
            open()
            return
        }
        mode.currentIndex = requestedMode ?? 0
        mode.previous = mode.currentIndex
        restoreText()
        minutes.clear()
        message.text = progress.text ? "已恢复暂存文字。请重新核对工时、附件和接手人。" : ""
        function add(items, source) {
            for (const item of items)
                files.append({fileId: item.id, label: item.name + " · " + source,
                              bytes: item.size, included: false})
        }
        add(controller.descriptionAttachments, "事件描述")
        for (const entry of controller.timeline) {
            if (entry.type === "progress" && entry.occurredAtMs > last) {
                latest = entry.content
                last = entry.occurredAtMs
            }
            add(entry.attachments, entry.occurredAt)
        }
        open()
    }

    Dialog {
        id: discardText
        title: "放弃当前操作的回传文字？"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: if (root.clearDraft()) root.close()
    }
    ReturnEvidenceDialog {
        id: evidence
        controller: root.controller
        operation: root.operation
        existingText: progress.text
        onAppendRequested: content => {
            progress.text += (progress.text.length ? "\n\n" : "") + content
            progress.cursorPosition = progress.length
            message.text = "已追加选中内容。请检查是否包含敏感信息，再预览提交。"
        }
    }
    ListModel { id: files }
    Connections {
        target: root.controller
        function onSelectedIssueChanged() { root.refreshStatus() }
        function onRelayReturnReady(bytes) {
            if (!root.visible || root.step !== "connect") return
            root.pending = true
            message.text = "正在核对团队事件…"
            root.client.previewReturn(bytes, root.operation)
        }
        function onRelayImportFinished(issueId) {
            if (root.visible && root.submittedRevision) root.finishSync("")
        }
        function onRelayImportFailed(reason) {
            if (root.visible && root.submittedRevision) root.finishSync(reason)
        }
        function onWorkspacePathChanged() {
            evidence.close()
            discardText.close()
            root.issue = null
            root.refreshStatus()
            if (root.visible) root.close()
        }
        function onMaterialJobFinished(importing, error) {
            if (importing || !root.visible) return
            message.text = error
            if (!error.length) {
                root.clearDraft()
                root.refreshStatus()
                root.close()
            }
        }
    }
    FileDialog {
        id: output
        title: "另存为新文件"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "itr"
        nameFilters: ["Desk 回传文件 (*.itr)"]
        onAccepted: root.prepare(selectedFile)
    }
    contentItem: ColumnLayout {
        enabled: !root.busy
        ColumnLayout {
            visible: root.step === "edit"
            Layout.fillWidth: true
            Layout.fillHeight: true
            RowLayout {
                ComboBox {
                    id: mode
                    model: ["更新进展", "移交事件", "结案"]
                    objectName: "relayDraftMode"
                    property int previous: 0
                    onActivated: {
                        if (previous === currentIndex) return
                        root.restoreText()
                        previous = currentIndex
                        minutes.clear()
                        for (let i = 0; i < files.count; ++i) files.setProperty(i, "included", false)
                        root.totalBytes = 0
                        root.refreshStatus()
                        message.text = "已切换操作，请重新核对工时、附件和接手人。"
                    }
                    Layout.preferredWidth: 140
                }
                Label { text: root.bodyLabel; Layout.fillWidth: true }
                Button { text: "选取记录…"; onClicked: evidence.begin() }
                Button {
                    text: "填入最近进展"
                    enabled: root.latest.length > 0 && !progress.text.length
                    onClicked: progress.text = root.latest
                }
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 140
                Layout.minimumHeight: 50
                TextArea {
                    id: progress
                    objectName: "relayDraftText"
                    onTextChanged: {
                        if (!root.restoring && root.visible && root.issue && root.step === "edit")
                            root.controller.queueReturnDraft(root.issue.id, root.operation, text)
                    }
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    placeholderText: root.handoff ? "交接背景、已完成的工作、下一步和注意事项" :
                        root.closingEvent ? "填写最终结论、验证结果和遗留事项" : "仅填写可公开给团队的内容"
                }
            }
            Label {
                Layout.fillWidth: true
                text: (root.bodyBytes > root.bodyLimit ? "超出正文限制，请精简 · " : "") +
                      root.bodyBytes + " / " + root.bodyLimit + " 字节（UTF-8）"
                font.bold: root.bodyBytes > root.bodyLimit
            }
            TextField {
                id: minutes
                Layout.fillWidth: true
                placeholderText: "当前环节累计分钟数（填写会覆盖，留空不改）"
                validator: IntValidator { bottom: 0; top: 525600 }
            }
            Label { text: "可选附件 · 已选 " + (root.totalBytes / 1048576).toFixed(2) + " / 10 MiB" }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: files
                ScrollBar.vertical: ScrollBar {}
                delegate: CheckBox {
                    required property int index
                    required property string label
                    required property bool included
                    required property real bytes
                    width: ListView.view.width
                    checked: included
                    text: label
                    onToggled: {
                        files.setProperty(index, "included", checked)
                        root.totalBytes += checked ? bytes : -bytes
                    }
                }
            }
        }
        ColumnLayout {
            visible: root.step === "connect"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Label { text: "核对团队事件"; font.bold: true }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "预览只读取团队信息。确认后才发送文字、工时与所选附件。"
            }
            RelayConnectionFields {
                id: connection
                client: root.client
                Layout.fillWidth: true
            }
            Item { Layout.fillHeight: true }
        }
        ScrollView {
            visible: root.step === "review"
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                readOnly: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                text: root.previewText
            }
        }
        RowLayout {
            visible: root.step === "review" && root.handoff
            Label { text: "接手人" }
            ComboBox {
                id: recipient
                Layout.fillWidth: true
                Layout.minimumWidth: 130
                textRole: "label"
                valueRole: "id"
                displayText: currentIndex < 0 ? "请选择接手人" : currentText
            }
            Label { text: "跟催期限（分钟）" }
            TextField {
                id: offerMinutes
                Layout.preferredWidth: 90
                validator: RegularExpressionValidator { regularExpression: /[1-9][0-9]{0,4}/ }
            }
        }
        Label {
            visible: root.step === "review" && root.handoff && recipient.currentIndex >= 0
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            text: "邀请成员 ID：" + (recipient.currentValue || "")
        }
        CheckBox {
            id: acknowledge
            visible: root.step === "review" && root.closingEvent
            text: "我已核对事件及结论，确认结束该团队事件"
        }
        Item { visible: root.step === "done"; Layout.fillHeight: true }
        Label {
            id: message
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            visible: text.length > 0
        }
        RowLayout {
            Button {
                text: root.step === "done" || !progress.text.length ? "关闭" : "暂存文字并关闭"
                onClicked: root.step === "done" ? root.close() : root.keepDraft()
            }
            Button {
                visible: root.step === "edit" && progress.text.trim().length > 0
                text: "放弃文字"
                onClicked: discardText.open()
            }
            Item { Layout.fillWidth: true }
            Button {
                visible: root.needsUpdate && (root.step === "done" || root.step === "connect")
                text: root.step === "done" ? "核对并更新材料" : "暂存并核对"
                onClicked: {
                    if (!root.controller.flushDrafts()) {
                        message.text = "暂存失败，请检查工作区后重试。"
                        return
                    }
                    root.refreshStatus()
                    root.checkAfterClose = true
                    root.close()
                }
            }
            Button {
                visible: root.step === "edit" && root.operation === "progress"
                text: "另存为 .itr…"
                enabled: root.valid
                onClicked: output.open()
            }
            Button {
                visible: root.step === "edit"
                text: "在线回传…"
                enabled: root.valid
                onClicked: { message.text = ""; root.step = "connect" }
            }
            Button {
                visible: root.step === "connect" || root.step === "review"
                text: "返回编辑"
                onClicked: { root.clearSession(); root.step = "edit"; message.text = "" }
            }
            Button {
                visible: root.step === "connect"
                text: "预览"
                enabled: connection.ready
                onClicked: {
                    if (root.client.sessionLabel) root.prepare("")
                    else {
                        root.pending = true
                        connection.login()
                    }
                }
            }
            Button {
                visible: root.step === "review"
                text: root.handoff ? "确认发出邀请" : root.closingEvent ? "确认结案" : "确认提交给团队"
                enabled: root.handoff ? recipient.currentIndex >= 0 && offerMinutes.acceptableInput &&
                         Number(offerMinutes.text) <= 43200 : !root.closingEvent || acknowledge.checked
                onClicked: {
                    root.pending = true
                    message.text = "正在提交，请勿退出…"
                    root.client.confirmReturn(root.handoff ? recipient.currentValue : "",
                                              root.handoff ? Number(offerMinutes.text) : 0)
                }
            }
        }
    }
}
