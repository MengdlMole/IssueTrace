pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Pane {
    id: root
    objectName: "issueEditorList"
    required property var controller
    required property var statusOptions
    property string selectedIssueId: ""
    signal issueRequested(string issueId)

    function statusLabel(value) {
        for (let i = 0; i < statusOptions.length; ++i)
            if (statusOptions[i].value === value) return statusOptions[i].label
        return value
    }
    required property double clockNow
    readonly property var sections: [
        {key:"attention", label:"关注", hint:"到期提醒优先，其次是等待处理或长时间没有更新的事件"},
        {key:"today", label:"今日", hint:"今天收到或今天设有提醒的未完成事件"},
        {key:"waiting", label:"等待", hint:"已标记为等待的事件"},
        {key:"running", label:"计时", hint:"正在计时的事件"}
    ]
    readonly property string section: sections[Math.max(0, tabs.currentIndex)].key
    readonly property bool filtering: searchInput.text.trim().length > 0 || priorityFilter.currentIndex > 0
    readonly property color muted: Qt.alpha(palette.text, 0.76)
    function subtitle(issue, key) {
        if (key === "running") {
            const elapsed = Math.max(0, Math.floor((clockNow - issue.timerStartedAtMs) / 1000))
            const pad = n => String(n).padStart(2, "0")
            return "本次计时  " + pad(Math.floor(elapsed / 3600)) + ":" +
                   pad(Math.floor(elapsed / 60) % 60) + ":" + pad(elapsed % 60)
        }
        if (key === "attention") {
            if (issue.remindAt) return "提醒已到 · " + issue.remindAt
            return issue.status === "pending" ? "待处理 " + issue.ageText : issue.inactiveText + " 未更新"
        }
        if (key === "waiting")
            return "已等待 " + issue.statusDurationText + (issue.remindAt ? " · 提醒 " + issue.remindAt : "")
        if (key === "today") {
            if (issue.remindAt && issue.remindAt.slice(0, 10) === Qt.formatDate(new Date(clockNow), "yyyy-MM-dd"))
                return (issue.remindAtMs <= clockNow ? "提醒已到 " : "今日提醒 ") + issue.remindAt.slice(11)
            return "收到于 " + issue.createdAt.slice(11) + (issue.remindAt ? " · 提醒 " + issue.remindAt : "")
        }
        const modified = "修改于 " + issue.updatedAt
        if (issue.timerRunning) return "计时中 · " + (issue.progress || modified)
        return modified + (issue.progress ? " · " + issue.progress : "")
    }
    function resetFilters() {
        searchDelay.stop()
        searchInput.clear()
        priorityFilter.currentIndex = 0
    }
    Connections {
        target: root.controller
        function onWorkspacePathChanged() {
            root.resetFilters()
            sortFilter.currentIndex = 0
            tabs.currentIndex = 0
        }
    }
    component EventCard: ItemDelegate {
        id: card
        required property var modelData
        property string sectionKey: ""
        readonly property string detail: root.subtitle(modelData, sectionKey)
        width: ListView.view.width - 12
        height: Math.max(60, contentItem.implicitHeight + 16)
        highlighted: root.selectedIssueId === modelData.id
        hoverEnabled: true
        readonly property string heading: (modelData.relayEventId ? "团队 #" + modelData.relayEventId + "  " : "") + modelData.title
        Accessible.name: heading + "，" + root.statusLabel(modelData.status) + "，" + detail
        onClicked: root.issueRequested(modelData.id)
        Keys.onReturnPressed: click()
        ToolTip.visible: hovered && (headline.truncated || subline.truncated)
        ToolTip.delay: 550
        ToolTip.text: (heading + " · " + detail).slice(0, 240).replace(/&/g, "&amp;").replace(/</g, "&lt;")
        background: Rectangle {
            radius: 8
            color: card.highlighted ? palette.highlight :
                   card.down ? palette.midlight : card.hovered ? palette.alternateBase : palette.base
            border.width: card.visualFocus ? 2 : 1
            border.color: card.visualFocus ? palette.text : card.highlighted ? palette.highlight : palette.midlight
        }
        contentItem: ColumnLayout {
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                Label {
                    id: headline
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: card.heading
                    textFormat: Text.PlainText
                    color: card.highlighted ? palette.highlightedText : palette.text
                    font.bold: true
                    elide: Text.ElideRight
                }
                Label {
                    text: root.statusLabel(card.modelData.status)
                    color: card.highlighted ? palette.highlightedText : root.muted
                    font.pixelSize: 12
                }
            }
            Label {
                id: subline
                Layout.fillWidth: true
                text: card.detail
                textFormat: Text.PlainText
                color: card.highlighted ? palette.highlightedText : root.muted
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }
    }
    function applyFilter() {
        searchDelay.stop()
        controller.filterEditorIssues(priorityFilter.currentValue,
                                      sortFilter.currentValue, searchInput.text)
    }

    padding: 0

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            spacing: 7
            RowLayout {
                Layout.fillWidth: true
                Label { text: "我的工作台"; font.pixelSize: 17; font.bold: true; Layout.fillWidth: true }
                QuietButton {
                    visible: root.filtering
                    text: "清除筛选"
                    onClicked: { root.resetFilters(); root.applyFilter() }
                }
            }
            TextField {
                id: searchInput
                objectName: "worklistSearch"
                Accessible.name: "搜索工作台和全部事件"
                Layout.fillWidth: true
                placeholderTextColor: root.muted
                placeholderText: "搜索事件、标签或记录"
                onTextEdited: searchDelay.restart()
                onAccepted: root.applyFilter()
            }
            RowLayout {
                Layout.fillWidth: true
                ComboBox {
                    id: priorityFilter
                    Accessible.name: "按优先级筛选"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 120
                    model: [{value:"",label:"全部优先级"},{value:"urgent",label:"紧急"},
                        {value:"high",label:"高"},{value:"normal",label:"普通"},{value:"low",label:"低"}]
                    textRole: "label"; valueRole: "value"
                    onActivated: root.applyFilter()
                }
                ComboBox {
                    id: sortFilter
                    Accessible.name: "事件排序"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 120
                    model: [{value:"updated_desc",label:"最近修改"},
                        {value:"created_desc",label:"事件时间"},
                        {value:"priority_desc",label:"优先级"}]
                    textRole: "label"; valueRole: "value"
                    onActivated: root.applyFilter()
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: palette.midlight }

        SplitView {
            orientation: Qt.Vertical
            Layout.fillWidth: true
            Layout.fillHeight: true

            Pane {
                SplitView.preferredHeight: focusList.count > 1 ? 210 : 140
                SplitView.minimumHeight: 130
                padding: 0
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 5
                    TabBar {
                        id: tabs
                        objectName: "worklistTabs"
                        Layout.fillWidth: true
                        Layout.margins: 4
                        spacing: 2
                        background: Item {}
                        onCurrentIndexChanged: if (focusList) focusList.positionViewAtBeginning()
                        Repeater {
                            model: root.sections
                            delegate: TabButton {
                                id: tab
                                required property var modelData
                                readonly property int count: (root.controller.worklists[modelData.key] || []).length
                                implicitHeight: 48
                                padding: 2
                                Accessible.name: modelData.label + " " + count + " 件"
                                Accessible.description: modelData.hint
                                ToolTip.visible: hovered || visualFocus
                                ToolTip.text: modelData.hint
                                background: Rectangle {
                                    radius: 7
                                    color: tab.checked ? palette.highlight :
                                           tab.down ? palette.midlight : tab.hovered ? palette.alternateBase : "transparent"
                                    border.width: tab.visualFocus ? 2 : 0
                                    border.color: palette.text
                                }
                                contentItem: Column {
                                    spacing: 1
                                    topPadding: Math.max(0, (height - counter.height - caption.height - spacing) / 2)
                                    Label {
                                        id: counter
                                        width: parent.width
                                        horizontalAlignment: Text.AlignHCenter
                                        text: tab.count > 999 ? "999+" : tab.count
                                        font.bold: true
                                        color: tab.checked ? palette.highlightedText : palette.text
                                    }
                                    Label {
                                        id: caption
                                        width: parent.width
                                        horizontalAlignment: Text.AlignHCenter
                                        text: tab.modelData.label
                                        font.pixelSize: 12
                                        color: tab.checked ? palette.highlightedText : root.muted
                                    }
                                }
                            }
                        }
                    }
                    ListView {
                        id: focusList
                        objectName: "worklistEvents"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        leftMargin: 5
                        spacing: 4
                        model: root.controller.worklists[root.section] || []
                        delegate: EventCard { sectionKey: root.section }
                        ScrollBar.vertical: ScrollBar {}
                        Label {
                            anchors.centerIn: parent
                            visible: !focusList.count
                            text: root.filtering ? "当前筛选下没有匹配事件" :
                                  root.section === "attention" ? "暂无需要关注的事件" :
                                  root.section === "today" ? "今天暂无新事件或提醒" :
                                  root.section === "waiting" ? "暂无等待中的事件" : "当前没有正在计时的事件"
                            color: root.muted
                        }
                    }
                }
            }
            Pane {
                SplitView.fillHeight: true
                SplitView.minimumHeight: 120
                padding: 0
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 5
                    Label {
                        Layout.leftMargin: 10
                        Layout.topMargin: 8
                        text: (root.filtering ? "筛选结果 · " : "全部事件 · ") + normalList.count
                        font.bold: true
                    }
                    ListView {
                        id: normalList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        leftMargin: 5
                        spacing: 4
                        model: root.controller.editorIssues
                        delegate: EventCard {}
                        ScrollBar.vertical: ScrollBar {}
                        Label {
                            anchors.centerIn: parent
                            visible: !normalList.count
                            text: root.filtering ? "没有匹配的事件" : "点击「记录事件」开始"
                            color: root.muted
                        }
                    }
                }
            }
        }
    }

    Timer { id: searchDelay; interval: 250; onTriggered: root.applyFilter() }
}
