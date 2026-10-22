import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    objectName: "timeSessionsDialog"
    required property var controller
    property string pendingDeleteId: ""
    property string pendingDeleteLabel: ""

    function timestamp(value) {
        return Qt.formatDateTime(value, "yyyy-MM-dd HH:mm:ss")
    }
    function resetNewSession() {
        const end = new Date()
        let start = new Date(end.getTime() - 60 * 60 * 1000)
        for (let i = 0; i < controller.selectedTimeSessions.length; ++i) {
            const ended = Number(controller.selectedTimeSessions[i].endedAtMs || 0)
            if (ended > start.getTime() && ended <= end.getTime())
                start = new Date(ended)
        }
        newEndedAt.text = timestamp(end)
        newStartedAt.text = timestamp(start)
    }
    function durationText(milliseconds) {
        const minutes = Math.floor(Number(milliseconds || 0) / 60000)
        const hours = Math.floor(minutes / 60)
        const seconds = Math.floor(Number(milliseconds || 0) / 1000) % 60
        return (hours > 0 ? hours + " 小时 " : "")
            + (minutes % 60) + " 分 " + seconds + " 秒"
    }
    function requestDelete(sessionId, label) {
        pendingDeleteId = sessionId
        pendingDeleteLabel = label
        deleteConfirm.open()
    }

    title: "计时明细"
    modal: true
    anchors.centerIn: parent
    width: Math.min(parent.width - 48, 860)
    height: Math.min(parent.height - 48, 680)
    standardButtons: Dialog.Close
    onOpened: resetNewSession()

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        Label {
            Layout.fillWidth: true
            text: "每次开始和暂停构成一个计时段。增删改后累计处理时间会立即重新计算。"
            color: palette.mid
            wrapMode: Text.Wrap
        }

        Frame {
            Layout.fillWidth: true
            ColumnLayout {
                anchors.fill: parent
                spacing: 7
                Label { text: "新增历史计时段"; font.bold: true }
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "开始" }
                    TextField {
                        id: newStartedAt
                        objectName: "newTimeSessionStartedAt"
                        Layout.fillWidth: true
                        placeholderText: "yyyy-MM-dd HH:mm:ss"
                        selectByMouse: true
                        enabled: !root.controller.selectedIssue.timerRunning
                    }
                    Label { text: "暂停" }
                    TextField {
                        id: newEndedAt
                        objectName: "newTimeSessionEndedAt"
                        Layout.fillWidth: true
                        placeholderText: "yyyy-MM-dd HH:mm:ss"
                        selectByMouse: true
                        enabled: !root.controller.selectedIssue.timerRunning
                    }
                    Button {
                        objectName: "addTimeSessionButton"
                        text: "新增"
                        enabled: !root.controller.selectedIssue.timerRunning
                        onClicked: {
                            if (root.controller.addSelectedIssueTimeSession(
                                    newStartedAt.text, newEndedAt.text))
                                root.resetNewSession()
                        }
                    }
                }
                Label {
                    visible: root.controller.selectedIssue.timerRunning === true
                    text: "计时正在运行，请先暂停后再维护明细。"
                    color: palette.accent
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: root.controller.selectedTimeSessions.length + " 个计时段"
                font.bold: true
            }
            Label {
                text: "累计 " + root.durationText(
                    root.controller.selectedIssue.trackedTotalMilliseconds)
                color: palette.mid
            }
            Item { Layout.fillWidth: true }
            Label {
                text: "开始时间 = 暂停时间时，该计时段会自动删除"
                color: palette.mid
                font.pixelSize: 11
            }
        }

        ListView {
            id: sessionList
            objectName: "editableTimeSessionList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 7
            model: root.controller.selectedTimeSessions
            delegate: Frame {
                required property var modelData
                width: sessionList.width
                height: 112
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 6
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: modelData.running ? "运行中" : root.durationText(
                                modelData.durationMilliseconds)
                            color: modelData.running ? palette.accent : palette.mid
                            font.bold: modelData.running
                        }
                        Item { Layout.fillWidth: true }
                        Button {
                            text: "保存"
                            enabled: !modelData.running &&
                                !root.controller.selectedIssue.timerRunning
                            onClicked: root.controller.saveSelectedIssueTimeSession(
                                modelData.id, sessionStartedAt.text, sessionEndedAt.text)
                        }
                        Button {
                            text: "删除"
                            enabled: !modelData.running &&
                                !root.controller.selectedIssue.timerRunning
                            onClicked: root.requestDelete(
                                modelData.id,
                                sessionStartedAt.text + " → " + sessionEndedAt.text)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: "开始" }
                        TextField {
                            id: sessionStartedAt
                            Layout.fillWidth: true
                            text: modelData.startedAt
                            selectByMouse: true
                            enabled: !modelData.running &&
                                !root.controller.selectedIssue.timerRunning
                        }
                        Label { text: "暂停" }
                        TextField {
                            id: sessionEndedAt
                            Layout.fillWidth: true
                            text: modelData.endedAt
                            selectByMouse: true
                            enabled: !modelData.running &&
                                !root.controller.selectedIssue.timerRunning
                        }
                    }
                }
            }
        }

        Label {
            Layout.alignment: Qt.AlignHCenter
            visible: sessionList.count === 0
            text: "尚无计时明细，可以在上方新增，或从事件记录页开始计时。"
            color: palette.mid
        }
        Label {
            Layout.fillWidth: true
            text: root.controller.status
            color: palette.mid
            font.pixelSize: 11
            elide: Text.ElideRight
        }
    }

    Dialog {
        id: deleteConfirm
        title: "删除计时段"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Cancel | Dialog.Ok
        onAccepted: {
            root.controller.deleteSelectedIssueTimeSession(root.pendingDeleteId)
            root.pendingDeleteId = ""
            root.pendingDeleteLabel = ""
        }
        onRejected: {
            root.pendingDeleteId = ""
            root.pendingDeleteLabel = ""
        }
        Label {
            width: 460
            text: "确定删除这个计时段吗？\n" + root.pendingDeleteLabel
            wrapMode: Text.Wrap
        }
    }
}
