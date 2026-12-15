import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    objectName: "timeDashboardDialog"
    required property var controller
    signal issueRequested(string issueId)
    readonly property color muted: palette.base.hslLightness < 0.5 ? "#bfc9d6" : "#516075"
    readonly property var bins: distribution.trend || []
    readonly property bool longRange: bins.length > 0 &&
        Number(bins[bins.length - 1].end.slice(0, 4)) - Number(bins[0].start.slice(0, 4)) > 1
    readonly property string metric: trendMetric.currentIndex === 1 ? "created" :
                                     trendMetric.currentIndex === 2 ? "closed" : "milliseconds"
    readonly property real peak: bins.reduce((n, b) => Math.max(n, b[metric]), 1)
    property date anchorDate: new Date()
    property var distribution: ({ok: true, items: [], totalMilliseconds: 0, sessionCount: 0})
    property string preset: "day"
    property var history: []
    property string dimension: "issue"
    readonly property var colors: [
        "#4f7cac", "#5c946e", "#d08c60", "#8b6f9e", "#c45d5d",
        "#4f9da6", "#b28b36", "#6d7f9a", "#8f9e55", "#a26769"
    ]

    function dateKey(value) { return Qt.formatDate(value, "yyyy-MM-dd") }
    function startOfWeek(value) {
        const offset = (value.getDay() + 6) % 7
        return new Date(value.getFullYear(), value.getMonth(), value.getDate() - offset)
    }
    function setRange(start, end) {
        startDate.text = dateKey(start)
        endDate.text = dateKey(end)
    }
    function applyPreset(value) {
        history = []
        preset = value
        for (let i = 0; i < presetBox.model.length; ++i) {
            if (presetBox.model[i].value === value) {
                presetBox.currentIndex = i
                break
            }
        }
        const base = new Date(anchorDate.getFullYear(), anchorDate.getMonth(), anchorDate.getDate())
        if (value === "day") {
            setRange(base, base)
            dimension = "issue"
        } else if (value === "week") {
            const start = startOfWeek(base)
            setRange(start, new Date(start.getFullYear(), start.getMonth(), start.getDate() + 6))
            dimension = "group"
        } else if (value === "month") {
            setRange(new Date(base.getFullYear(), base.getMonth(), 1),
                     new Date(base.getFullYear(), base.getMonth() + 1, 0))
            dimension = "group"
        } else if (value === "year") {
            setRange(new Date(base.getFullYear(), 0, 1), new Date(base.getFullYear(), 11, 31))
            dimension = "group"
        } else if (value === "all") {
            endDate.text = dateKey(new Date())
            dimension = "group"
        }
        syncDimensionBox()
        refresh()
    }
    function syncDimensionBox() {
        for (let i = 0; i < dimensionBox.model.length; ++i) {
            if (dimensionBox.model[i].value === dimension) {
                dimensionBox.currentIndex = i
                break
            }
        }
    }
    function refresh() {
        if (preset === "all") endDate.text = dateKey(new Date())
        distribution = controller.timeDistribution(preset === "all" ? "all" : startDate.text,
                                                   endDate.text, dimension)
        if (preset === "all" && distribution.ok) startDate.text = distribution.startDate
        chart.requestPaint()
    }
    function inspectRange(index) {
        const bin = bins[index]
        if (!bin || bins.length < 2) return
        history = history.concat([{start: distribution.startDate, end: distribution.endDate,
                                   presetIndex: presetBox.currentIndex, dimension: dimension}])
        preset = "custom"
        presetBox.currentIndex = presetBox.indexOfValue(preset)
        startDate.text = bin.start
        endDate.text = bin.end
        dimension = "issue"
        syncDimensionBox()
        refresh()
    }
    function previousRange() {
        if (!history.length) return
        const saved = history[history.length - 1]
        history = history.slice(0, -1)
        presetBox.currentIndex = saved.presetIndex
        preset = presetBox.currentValue
        startDate.text = saved.start
        endDate.text = saved.end
        dimension = saved.dimension
        syncDimensionBox()
        refresh()
    }
    function openForDate(value) {
        anchorDate = new Date(value)
        applyPreset("day")
        open()
    }
    function durationText(milliseconds) {
        if (milliseconds > 0 && milliseconds < 60000) return "不足 1 分钟"
        const minutes = Math.round(Number(milliseconds || 0) / 60000)
        if (minutes < 60) return minutes + " 分钟"
        const hours = Math.floor(minutes / 60)
        return hours + " 小时 " + (minutes % 60) + " 分钟"
    }

    readonly property string cycle: distribution.cycleCount ?
        durationText(distribution.averageCycle) : "暂无样本"
    function summaryText() {
        const d = distribution
        const lines = ["# 事件复盘 · " + d.startDate + (d.endDate === d.startDate ? "" : " 至 " + d.endDate),
            "", "- 新增 " + d.created + " 件，完成 " + d.closed + " 件，平均完成周期 " + cycle,
            "- 计时 " + d.timedIssues + " 件，累计投入 " + durationText(d.totalMilliseconds),
            "- 当前未完成 " + d.openNow + " 件，其中 7 天未更新 " + d.staleNow + " 件（截至 " +
                dateKey(new Date()) + "）", "", "## 耗时分布（" + dimensionBox.currentText + "）", ""]
        for (const row of d.items) {
            const name = row.label.replace(/\s+/g, " ")
            lines.push("- " + name + " · " + durationText(row.milliseconds) +
                       " · " + (row.ratio * 100).toFixed(1) + "%")
        }
        if (!d.items.length) lines.push("本区间没有计时记录。")
        if (dimension === "tag") lines.push("", "多标签事件的耗时在各标签间平分。")
        return lines.join("\n")
    }
    Connections {
        target: root.controller
        function onWorkspacePathChanged() {
            details.close()
            report.close()
            root.close()
            details.rows = []
            root.history = []
        }
    }
    readonly property bool rangeReady: distribution.ok && startDate.text === distribution.startDate &&
                                       endDate.text === distribution.endDate
    function inspectMetric(key, label) {
        if (!rangeReady) return
        const d = distribution
        const times = d.timeByIssue || {}
        const ids = new Set()
        const timed = key === "timed"
        if (!timed) {
            const selected = d[key + "Ids"] || []
            selected.forEach(id => ids.add(id))
        }
        const rows = controller.calendarIssues.filter(row => timed ? times[row.id] > 0 : ids.has(row.id))
        if (timed) rows.sort((a, b) => times[b.id] - times[a.id])
        else if (key === "closed") rows.sort((a, b) => b.resolvedAtMs - a.resolvedAtMs)
        else if (key === "created") rows.sort((a, b) => b.createdAtMs - a.createdAtMs)
        details.title = label + " · " + rows.length + " 件"
        details.scope = key.endsWith("Now") ? "当前工作区 · 不受日期范围限制" :
            d.startDate + (d.startDate === d.endDate ? "" : " 至 " + d.endDate)
        details.rows = rows.map(row => ({
            id: row.id, title: row.title, group: row.group_name || "默认分组",
            value: timed ? durationText(times[row.id]) :
                key === "closed" ? "完成 " + row.resolvedAt : "创建 " + row.createdAt
        }))
        detailSearch.clear()
        details.open()
        detailList.positionViewAtBeginning()
    }
    Dialog {
        id: details
        objectName: "dashboardEventDetails"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: Math.min(680, root.width - 24)
        height: Math.min(510, root.height - 24)
        property string scope
        property var rows: []
        standardButtons: Dialog.Close
        ColumnLayout {
            anchors.fill: parent
            Label { text: details.scope; color: root.muted }
            TextField {
                id: detailSearch
                Layout.fillWidth: true
                placeholderText: "在明细中搜索事件标题或分组"
                onTextChanged: detailList.positionViewAtBeginning()
            }
            ListView {
                id: detailList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                ScrollBar.vertical: ScrollBar {}
                readonly property string term: detailSearch.text.trim().toLowerCase()
                model: !term ? details.rows : details.rows.filter(row =>
                    row.title.toLowerCase().includes(term) || row.group.toLowerCase().includes(term))
                Label {
                    anchors.centerIn: parent
                    visible: !detailList.count
                    text: detailList.term ? "没有匹配的事件" : "暂无明细，请刷新大盘"
                }
                delegate: ItemDelegate {
                    required property var modelData
                    width: detailList.width
                    Accessible.name: modelData.title
                    contentItem: RowLayout {
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 3
                            Label {
                                Layout.fillWidth: true
                                text: modelData.title
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                font.bold: true
                            }
                            Label {
                                Layout.fillWidth: true
                                text: modelData.group
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: root.muted
                            }
                        }
                        Label { text: modelData.value + "  ›" }
                    }
                    onClicked: {
                        const id = modelData.id
                        details.close()
                        root.close()
                        root.issueRequested(id)
                    }
                }
            }
        }
    }
    Dialog {
        id: report
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: Math.min(660, root.width - 24)
        height: Math.min(500, root.height - 24)
        title: "复盘摘要 · 复制前可编辑"
        ColumnLayout {
            anchors.fill: parent
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                TextArea {
                    id: reportText
                    textFormat: TextEdit.PlainText
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                }
            }
            RowLayout {
                Item { Layout.fillWidth: true }
                Button { text: "关闭"; onClicked: report.close() }
                Button {
                    text: "复制 Markdown"
                    enabled: reportText.length > 0
                    onClicked: { reportText.selectAll(); reportText.copy() }
                }
            }
        }
    }

    title: "事件大盘"
    modal: true
    anchors.centerIn: parent
    width: Math.min(parent.width - 48, 940)
    height: Math.min(parent.height - 48, 680)
    standardButtons: Dialog.Close

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            ComboBox {
                id: presetBox
                objectName: "timeDashboardPreset"
                model: [
                    {value:"day", label:"所选日期"}, {value:"week", label:"本周"},
                    {value:"month", label:"本月"}, {value:"year", label:"本年"},
                    {value:"all", label:"全部"}, {value:"custom", label:"自定义"}
                ]
                textRole: "label"
                valueRole: "value"
                onActivated: root.applyPreset(currentValue)
            }
            TextField {
                id: startDate
                objectName: "timeDashboardStartDate"
                Layout.preferredWidth: 125
                placeholderText: "yyyy-MM-dd"
                selectByMouse: true
                onTextEdited: {
                    root.history = []
                    root.preset = "custom"
                    presetBox.currentIndex = presetBox.indexOfValue(root.preset)
                }
            }
            Label { text: "至"; color: palette.mid }
            TextField {
                id: endDate
                objectName: "timeDashboardEndDate"
                Layout.preferredWidth: 125
                placeholderText: "yyyy-MM-dd"
                selectByMouse: true
                onTextEdited: {
                    root.history = []
                    root.preset = "custom"
                    presetBox.currentIndex = presetBox.indexOfValue(root.preset)
                }
            }
            ComboBox {
                id: dimensionBox
                objectName: "timeDashboardDimension"
                model: [
                    {value:"issue", label:"按事件"},
                    {value:"group", label:"按分组"},
                    {value:"tag", label:"按标签"}, {value:"service", label:"按服务"},
                    {value:"assignee", label:"按处理人"}
                ]
                textRole: "label"
                valueRole: "value"
                onActivated: {
                    root.dimension = currentValue
                    root.refresh()
                }
            }
            Button { text: "刷新"; onClicked: root.refresh() }
            Button {
                visible: root.history.length > 0
                text: "返回上级区间"
                onClicked: root.previousRange()
            }
            Item { Layout.fillWidth: true }
        }

        Label {
            Layout.fillWidth: true
            visible: !root.distribution.ok
            text: root.distribution.error || "统计失败"
            color: "#b42318"
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.distribution.ok
            Repeater {
                model: [{title:"新增事件", key:"created", value:root.distribution.created || 0},
                        {title:"完成事件", key:"closed", value:root.distribution.closed || 0},
                        {title:"计时事件", key:"timed", value:root.distribution.timedIssues || 0},
                        {title:"累计投入", key:"timed", value:root.durationText(root.distribution.totalMilliseconds)}]
                delegate: Button {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 175
                    implicitHeight: 58
                    enabled: root.rangeReady && (modelData.key === "timed" ?
                        root.distribution.timedIssues > 0 : modelData.value > 0)
                    Accessible.name: modelData.title + " " + modelData.value
                    onClicked: root.inspectMetric(modelData.key, modelData.title)
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? Qt.alpha(palette.highlight, 0.12) : palette.alternateBase
                        border.color: parent.activeFocus ? palette.highlight : "transparent"
                    }
                    Label {
                        visible: parent.enabled
                        anchors.right: parent.right
                        anchors.rightMargin: 14
                        anchors.verticalCenter: parent.verticalCenter
                        text: "›"
                        color: root.muted
                    }
                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 14
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Label { text: modelData.title; color: root.muted }
                        Label { text: modelData.value; font.bold: true; font.pixelSize: 17 }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: root.distribution.ok
            Label {
                Layout.fillWidth: true
                text: "区间平均完成周期  " + root.cycle
                color: root.muted
                wrapMode: Text.Wrap
            }
            QuietButton {
                text: "当前未完成  " + (root.distribution.openNow || 0)
                enabled: root.rangeReady && root.distribution.openNow > 0
                onClicked: root.inspectMetric("openNow", "当前未完成")
            }
            QuietButton {
                text: "7 天未更新  " + (root.distribution.staleNow || 0)
                enabled: root.rangeReady && root.distribution.staleNow > 0
                onClicked: root.inspectMetric("staleNow", "未完成且 7 天未更新")
            }
            QuietButton {
                text: "生成复盘摘要"
                enabled: startDate.text === root.distribution.startDate && endDate.text === root.distribution.endDate
                onClicked: { reportText.text = root.summaryText(); report.open() }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: root.bins.length > 1
            ColumnLayout {
                Label { text: "趋势 · 点击细看"; font.bold: true }
                ComboBox {
                    id: trendMetric
                    model: ["投入时长", "新增事件", "完成事件"]
                    Accessible.name: "趋势指标"
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: root.bins
                    delegate: Item {
                        required property var modelData
                        required property int index
                        readonly property real amount: modelData[root.metric]
                        Layout.fillWidth: true
                        Layout.preferredWidth: 50
                        implicitHeight: 78
                        Rectangle {
                            width: parent.width * 0.70
                            height: parent.amount ? Math.max(2, 50 * parent.amount / root.peak) : 1
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 22
                            anchors.horizontalCenter: parent.horizontalCenter
                            radius: 3
                            color: parent.amount ? palette.highlight : palette.midlight
                            opacity: hover.hovered ? 1 : 0.78
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            text: root.longRange ? modelData.start.slice(0, 4) : modelData.start.slice(5)
                            color: root.muted
                            font.pixelSize: 12
                        }
                        HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: root.inspectRange(index) }
                        ToolTip.visible: hover.hovered
                        ToolTip.text: modelData.start + " 至 " + modelData.end + "\n" +
                            root.durationText(modelData.milliseconds) + " · 新增 " +
                            modelData.created + " · 完成 " + modelData.closed + "\n点击查看区间内的事件耗时"
                    }
                }
            }
        }
        Label {
            visible: root.distribution.ok
            Layout.fillWidth: true
            text: (root.distribution.sessionCount || 0) + " 个计时段  ·  " +
                  (root.dimension === "tag" ? "多标签耗时平均分配" :
                   root.dimension === "issue" ? "点击右侧事件可进入处理记录" : "按当前事件属性汇总")
            color: root.muted
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: palette.midlight }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 24

            Item {
                Layout.preferredWidth: 360
                Layout.minimumWidth: 260
                Layout.fillHeight: true
                Canvas {
                    id: chart
                    anchors.fill: parent
                    onPaint: {
                        const context = getContext("2d")
                        context.clearRect(0, 0, width, height)
                        const size = Math.min(width, height) - 36
                        const cx = width / 2
                        const cy = height / 2
                        const outer = Math.max(10, size / 2)
                        const inner = outer * 0.57
                        let angle = -Math.PI / 2
                        const items = root.distribution.items || []
                        for (let i = 0; i < items.length; ++i) {
                            const next = angle + Number(items[i].ratio || 0) * Math.PI * 2
                            context.beginPath()
                            context.arc(cx, cy, outer, angle, next, false)
                            context.arc(cx, cy, inner, next, angle, true)
                            context.closePath()
                            context.fillStyle = root.colors[i % root.colors.length]
                            context.fill()
                            angle = next
                        }
                    }
                }
                Column {
                    anchors.centerIn: parent
                    width: Math.max(50, (Math.min(parent.width, parent.height) - 36) * 0.49)
                    spacing: 3
                    Label {
                        width: parent.width
                        text: root.durationText(root.distribution.totalMilliseconds)
                        font.pixelSize: 18
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 12
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                    Label {
                        width: parent.width
                        text: root.distribution.items && root.distribution.items.length > 0
                            ? root.distribution.items.length + " 个统计项" : "暂无计时数据"
                        color: root.muted
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }

            ListView {
                id: distributionList
                objectName: "timeDistributionList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: root.distribution.items || []
                delegate: Frame {
                    required property var modelData
                    required property int index
                    width: distributionList.width
                    height: 62
                    TapHandler {
                        enabled: root.dimension === "issue"
                        onTapped: {
                            const issueId = modelData.key.slice(6)
                            root.close()
                            root.issueRequested(issueId)
                        }
                    }
                    HoverHandler { cursorShape: root.dimension === "issue" ? Qt.PointingHandCursor : Qt.ArrowCursor }
                    RowLayout {
                        anchors.fill: parent
                        Rectangle {
                            Layout.preferredWidth: 12
                            Layout.preferredHeight: 12
                            radius: 6
                            color: root.colors[index % root.colors.length]
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                textFormat: Text.PlainText
                                text: modelData.label
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            ProgressBar {
                                Layout.fillWidth: true
                                from: 0
                                to: 1
                                value: Number(modelData.ratio || 0)
                            }
                        }
                        ColumnLayout {
                            Label {
                                text: (Number(modelData.ratio || 0) * 100).toFixed(1) + "%"
                                font.bold: true
                                horizontalAlignment: Text.AlignRight
                            }
                            Label {
                                text: root.durationText(modelData.milliseconds)
                                color: root.muted
                            }
                        }
                    }
                }
            }
        }
    }
}
