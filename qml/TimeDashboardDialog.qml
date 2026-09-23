import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    objectName: "timeDashboardDialog"
    required property var controller
    property date anchorDate: new Date()
    property var distribution: ({ok: true, items: [], totalMilliseconds: 0, sessionCount: 0})
    property string preset: "day"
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
            setRange(new Date(1970, 0, 1), new Date())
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
        distribution = controller.timeDistribution(startDate.text, endDate.text, dimension)
        chart.requestPaint()
    }
    function openForDate(value) {
        anchorDate = new Date(value)
        applyPreset("day")
        open()
    }
    function durationText(milliseconds) {
        const minutes = Math.round(Number(milliseconds || 0) / 60000)
        if (minutes < 60) return minutes + " 分钟"
        const hours = Math.floor(minutes / 60)
        return hours + " 小时 " + (minutes % 60) + " 分钟"
    }

    title: "事件耗时大盘"
    modal: true
    anchors.centerIn: parent
    width: Math.min(parent.width - 48, 940)
    height: Math.min(parent.height - 48, 680)
    standardButtons: Dialog.Close

    ColumnLayout {
        anchors.fill: parent
        spacing: 12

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
                    root.preset = "custom"
                    presetBox.currentIndex = 5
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
                    root.preset = "custom"
                    presetBox.currentIndex = 5
                }
            }
            ComboBox {
                id: dimensionBox
                objectName: "timeDashboardDimension"
                model: [
                    {value:"issue", label:"按事件"},
                    {value:"group", label:"按分组"},
                    {value:"tag", label:"按标签"}
                ]
                textRole: "label"
                valueRole: "value"
                onActivated: {
                    root.dimension = currentValue
                    root.refresh()
                }
            }
            Button { text: "刷新"; onClicked: root.refresh() }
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
            Label {
                text: "总投入 " + root.durationText(root.distribution.totalMilliseconds)
                font.pixelSize: 18
                font.bold: true
            }
            Label {
                text: "· " + Number(root.distribution.sessionCount || 0) + " 个计时段"
                color: palette.mid
            }
            Item { Layout.fillWidth: true }
            Label {
                visible: root.dimension === "tag"
                text: "多标签事件的耗时会在标签间平均分配"
                color: palette.mid
                font.pixelSize: 11
            }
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
                    width: parent.width * 0.48
                    spacing: 3
                    Label {
                        width: parent.width
                        text: root.durationText(root.distribution.totalMilliseconds)
                        font.pixelSize: 20
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                    Label {
                        width: parent.width
                        text: root.distribution.items && root.distribution.items.length > 0
                            ? root.distribution.items.length + " 个统计项" : "暂无计时数据"
                        color: palette.mid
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
                                color: palette.mid
                            }
                        }
                    }
                }
            }
        }
    }
}
