pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

ColumnLayout {
    id: bar
    required property var controller
    required property var statuses
    property string groupPath: ""
    property var tags: []
    property string view: ""
    property bool expanded: false
    readonly property bool pending: delay.running
    readonly property bool invalidDuration: maximum.value > 0 && maximum.value < minimum.value
    readonly property int advancedCount: [service.choice, version.choice, reporter.choice, owner.choice,
        ticket.text.trim(), minimum.value, maximum.value, days.currentIndex, conclusionBox.currentIndex].filter(v => !!v).length
    signal requested(var filters)
    spacing: 9

    objectName: "managementFilters"
    property string sort: "updated_desc"
    property bool compact: false
    readonly property string queryText: search.text.trim()
    readonly property string queryScope: scope.currentValue || ""
    readonly property string storageKey: "views/" + Qt.md5(controller.workspacePath || "")
    property var views: []
    Settings { id: preferences; category: "deskSearch" }
    Component.onCompleted: Qt.callLater(loadStartupView)
    function loadStartupView() {
        loadViews()
        const startup = views.find(v => v.startup)
        if (startup) restore(startup.filters)
    }
    function loadViews() {
        try {
            const list = JSON.parse(preferences.value(storageKey, "[]"))
            views = Array.isArray(list) ? list.filter(v => v && v.name && v.filters) : []
        } catch (e) { views = [] }
    }
    function persist(list) {
        preferences.setValue(storageKey, JSON.stringify(list))
        preferences.sync()
        views = list
    }
    function saveView(name, startup, replace) {
        name = name.trim()
        const index = views.findIndex(v => v.name === name)
        if (!name || invalidDuration || (index >= 0 && !replace)) return
        const list = views.map(v => startup && v.startup ? Object.assign({}, v, {startup: false}) : v)
        list[index < 0 ? list.length : index] = {name: name, filters: snapshot(), startup: !!startup}
        persist(list)
    }
    function editView(name) {
        viewName.text = name
        saveDialog.replacing = !!name
        startupView.checked = views.some(v => v.name === name && v.startup)
        saveDialog.open()
    }
    function restore(f) {
        search.text = f.text
        view = f.view
        groupPath = f.group
        tags = f.tags ? f.tags.split(",") : []
        for (const [box, value] of [[scope, f.scope], [priority, f.priority],
                                   [statusBox, f.status], [days, f.days],
                                   [conclusionBox, f.conclusion || ""]])
            box.currentIndex = Math.max(0, box.indexOfValue(value))
        dateField.currentIndex = f.dateField === "created" ? 1 : 0
        service.choice = f.service
        version.choice = f.version
        owner.choice = f.assignee
        reporter.choice = f.reporter
        ticket.text = f.ticket
        minimum.value = f.minimum
        maximum.value = f.maximum
        sort = f.sort
        compact = f.compact
        apply()
    }
    function apply() {
        delay.stop()
        requested(snapshot())
    }
    function snapshot() {
        return {sort: sort, compact: compact, text: search.text, scope: scope.currentValue, view: view,
            status: statusBox.currentValue, priority: priority.currentValue,
            conclusion: conclusionBox.currentValue,
            group: groupPath, tags: tags.join(","), exactFields: true,
            service: service.choice, version: version.choice, ticket: ticket.text,
            reporter: reporter.choice, assignee: owner.choice,
            minimum: minimum.value, maximum: maximum.value,
            dateField: dateField.currentIndex ? "created" : "updated", days: days.currentValue}
    }
    function clearAll() {
        search.clear()
        ticket.clear()
        service.choice = version.choice = reporter.choice = owner.choice = ""
        priority.currentIndex = statusBox.currentIndex = scope.currentIndex = 0
        days.currentIndex = dateField.currentIndex = conclusionBox.currentIndex = 0
        minimum.value = maximum.value = 0
        tags = []
        groupPath = view = ""
        apply()
    }
    function toggleTag(tag) {
        tags = tags.includes(tag) ? tags.filter(t => t !== tag) : tags.concat([tag])
        apply()
    }
    function conditions() {
        const result = []
        function add(label, clear) { result.push({label: label, clear: clear}) }
        if (search.text.trim()) add(scope.currentText + " · " + search.text.trim(), () => search.clear())
        if (groupPath) add(groupPath === "__default__" ? "默认分组" : groupPath, () => groupPath = "")
        for (const box of [statusBox, priority, conclusionBox])
            if (box.currentIndex > 0) add(box.currentText, () => box.currentIndex = 0)
        for (const box of [owner, reporter, service, version])
            if (box.choice) add(box.caption + " · " + box.choice, () => box.choice = "")
        if (ticket.text.trim()) add("跟踪单 · " + ticket.text.trim(), () => ticket.clear())
        if (days.currentIndex > 0) add(dateField.currentText + " · " + days.currentText, () => days.currentIndex = 0)
        if (minimum.value || maximum.value)
            add(minimum.value + " – " + (maximum.value || "不限") + " 分钟", () => { minimum.value = maximum.value = 0 })
        for (const tag of tags) add("#" + tag, () => tags = tags.filter(t => t !== tag))
        return result
    }

    Timer { id: delay; interval: 220; onTriggered: bar.apply() }
    Shortcut {
        sequences: [StandardKey.Find]
        enabled: bar.visible && bar.enabled && !bar.Overlay.overlay?.visible
        onActivated: { search.forceActiveFocus(); search.selectAll() }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 5
        Label { text: "事件管理"; font.pixelSize: 20; font.bold: true; Layout.rightMargin: 12 }
        Repeater {
            model: [{key:"",label:"全部"}, {key:"open",label:"未完成"}, {key:"unassigned",label:"未分配"},
                    {key:"stale",label:"7 天未更新"}, {key:"running",label:"计时中"}, {key:"relay",label:"来自 Relay"}]
            delegate: QuietButton {
                required property var modelData
                readonly property bool active: bar.view === modelData.key
                text: modelData.label
                font.bold: active
                palette.buttonText: bar.palette.text
                background: Rectangle {
                    radius: 7
                    color: parent.active ? Qt.alpha(bar.palette.highlight, 0.19) :
                           parent.hovered ? palette.alternateBase : "transparent"
                    border.color: parent.activeFocus ? palette.highlight : "transparent"
                }
                onClicked: { bar.view = modelData.key; bar.apply() }
            }
        }
        Item { Layout.fillWidth: true }
        QuietButton {
            text: "常用筛选 ▾"
            onClicked: menu.popup()
            Menu {
                id: menu
                MenuItem { text: "保存当前视图…"; enabled: !bar.invalidDuration
                    onTriggered: bar.editView("") }
                MenuSeparator { visible: bar.views.length > 0 }
                Instantiator {
                    model: bar.views
                    delegate: MenuItem {
                        required property var modelData
                        text: (modelData.startup ? "★ " : "") + modelData.name.replace(/&/g, "&&")
                        onTriggered: bar.restore(modelData.filters)
                    }
                    onObjectAdded: (i, item) => menu.insertItem(i + 2, item)
                    onObjectRemoved: (i, item) => menu.removeItem(item)
                }
                Menu {
                    id: updateMenu
                    title: "用当前条件更新…"
                    enabled: bar.views.length > 0 && !bar.invalidDuration
                    Instantiator {
                        model: bar.views
                        delegate: MenuItem {
                            required property var modelData
                            text: modelData.name.replace(/&/g, "&&")
                            onTriggered: bar.editView(modelData.name)
                        }
                        onObjectAdded: (i, item) => updateMenu.insertItem(i, item)
                        onObjectRemoved: (i, item) => updateMenu.removeItem(item)
                    }
                }
                Menu {
                    id: removeMenu
                    title: "移除常用筛选"
                    enabled: bar.views.length > 0
                    Instantiator {
                        model: bar.views
                        delegate: MenuItem {
                            required property var modelData
                            text: modelData.name.replace(/&/g, "&&")
                            onTriggered: {
                                const name = modelData.name
                                Qt.callLater(() => bar.persist(bar.views.filter(v => v.name !== name)))
                            }
                        }
                        onObjectAdded: (i, item) => removeMenu.insertItem(i, item)
                        onObjectRemoved: (i, item) => removeMenu.removeItem(item)
                    }
                }
            }
        }
        Dialog {
            id: saveDialog
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: 360
            modal: true
            property bool replacing: false
            title: replacing ? "更新常用筛选" : "保存常用筛选"
            onOpened: if (!replacing) viewName.forceActiveFocus()
            onAccepted: bar.saveView(viewName.text, startupView.checked, replacing)
            ColumnLayout {
                anchors.fill: parent
                TextField {
                    id: viewName
                    readOnly: saveDialog.replacing
                    Layout.fillWidth: true
                    maximumLength: 32
                    placeholderText: "例如：支付组本周待跟进"
                    onAccepted: if (confirmSave.enabled) saveDialog.accept()
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: saveDialog.replacing ? "将用当前筛选条件、分组、排序和显示密度覆盖此视图。" :
                        bar.views.some(v => v.name === viewName.text.trim()) ?
                        "名称已存在，请换一个名称" : "保存筛选条件、分组、排序和显示密度"
                }
                CheckBox {
                    id: startupView
                    text: "打开此工作区时默认使用"
                }
                RowLayout {
                    Item { Layout.fillWidth: true }
                    Button { text: "取消"; onClicked: saveDialog.reject() }
                    Button {
                        id: confirmSave
                        text: saveDialog.replacing ? "确认更新" : "保存"
                        enabled: !!viewName.text.trim() && (saveDialog.replacing ||
                            !bar.views.some(v => v.name === viewName.text.trim()))
                        onClicked: saveDialog.accept()
                    }
                }
            }
        }
        QuietButton {
            objectName: "resetManagementFiltersButton"
            text: "重置筛选"
            enabled: !!bar.view || chips.count > 0 || scope.currentIndex > 0
            onClicked: bar.clearAll()
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        ComboBox {
            id: scope
            objectName: "managementScope"
            Accessible.name: "搜索范围"
            model: [{value:"",label:"全部内容"}, {value:"title",label:"事件标题"},
                    {value:"timeline",label:"时间线"}, {value:"attachment",label:"附件名"},
                    {value:"id",label:"事件 ID"}]
            textRole: "label"; valueRole: "value"
            onActivated: bar.apply()
        }
        TextField {
            id: search
            objectName: "managementSearchInput"
            Layout.fillWidth: true
            Layout.minimumWidth: 100
            Layout.preferredHeight: 32
            leftPadding: 10
            background: Rectangle {
                radius: 6
                color: bar.palette.base
                border.width: search.activeFocus ? 2 : 1
                border.color: search.activeFocus ? bar.palette.highlight : bar.palette.mid
            }
            Accessible.name: "检索事件"
            selectByMouse: true
            placeholderText: scope.currentValue === "id" ? "本地 ID 片段或 Relay #编号" :
                "空格组合关键词，双引号匹配短语"
            onTextEdited: delay.restart()
            onAccepted: bar.apply()
            Keys.onEscapePressed: { clear(); bar.apply() }
        }
        ComboBox {
            id: statusBox
            Accessible.name: "事件状态"
            model: [{value:"",label:"全部状态"}].concat(bar.statuses)
            textRole: "label"; valueRole: "value"
            onActivated: bar.apply()
        }
        ComboBox {
            id: priority
            Accessible.name: "优先级"
            model: [{value:"",label:"全部优先级"},{value:"urgent",label:"紧急"},
                    {value:"high",label:"高"},{value:"normal",label:"普通"},{value:"low",label:"低"}]
            textRole: "label"; valueRole: "value"
            onActivated: bar.apply()
        }
        Button {
            objectName: "advancedFiltersButton"
            function activate() { bar.expanded = !bar.expanded }
            text: (bar.expanded ? "收起筛选" : "更多筛选") + (bar.advancedCount ? " · " + bar.advancedCount : "")
            onClicked: activate()
        }
    }

    component OptionBox: ComboBox {
        required property string caption
        required property var options
        property string choice: ""
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.maximumWidth: grid.width / 4
        Layout.preferredWidth: 170
        Accessible.name: caption
        model: ["全部" + caption].concat(options)
        displayText: choice ? caption + " · " + choice : "全部" + caption
        ToolTip.visible: hovered && !!choice
        ToolTip.text: displayText
        onActivated: { choice = currentIndex > 0 ? currentText : ""; bar.apply() }
        onChoiceChanged: currentIndex = Math.max(0, model.indexOf(choice))
        onModelChanged: currentIndex = Math.max(0, model.indexOf(choice))
    }
    Rectangle {
        objectName: "advancedFiltersPanel"
        Layout.fillWidth: true
        Layout.preferredHeight: grid.implicitHeight + 20
        visible: bar.expanded
        color: palette.alternateBase
        radius: 8
        GridLayout {
            id: grid
            anchors.fill: parent
            anchors.margins: 10
            columns: 4
            uniformCellWidths: true
            columnSpacing: 10
            rowSpacing: 8
            OptionBox { id: owner; caption: "处理人"; options: bar.controller.assigneeOptions }
            OptionBox { id: reporter; caption: "提出人"; options: bar.controller.reporterOptions }
            OptionBox { id: service; caption: "服务"; options: bar.controller.serviceOptions }
            OptionBox { id: version; caption: "版本"; options: bar.controller.versionOptions }
            ComboBox {
                id: dateField
                Layout.fillWidth: true
                model: ["最后更新", "创建时间"]
                Accessible.name: "日期字段"
                onActivated: bar.apply()
            }
            ComboBox {
                id: days
                Layout.fillWidth: true
                model: [{label:"不限时间",value:0},{label:"今天",value:1},{label:"近 7 天",value:7},
                        {label:"近 30 天",value:30},{label:"近 90 天",value:90}]
                textRole: "label"; valueRole: "value"
                Accessible.name: "时间范围"
                onActivated: bar.apply()
            }
            TextField {
                id: ticket
                Layout.fillWidth: true
                Accessible.name: "跟踪单"
                placeholderText: "跟踪单包含…"
                onTextEdited: delay.restart()
                onAccepted: bar.apply()
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 3
                SpinBox {
                    id: minimum
                    Layout.fillWidth: true
                    Layout.minimumWidth: 64
                    from: 0; to: 100000; editable: true
                    Accessible.name: "最少处理分钟数"
                    onValueModified: delay.restart()
                }
                Label { text: "–" }
                SpinBox {
                    id: maximum
                    Layout.fillWidth: true
                    Layout.minimumWidth: 64
                    from: 0; to: 100000; editable: true
                    Accessible.name: "最多处理分钟数，0 不限"
                    onValueModified: delay.restart()
                }
            }
            ComboBox {
                id: conclusionBox
                objectName: "managementConclusionFilter"
                Layout.fillWidth: true
                Accessible.name: "事件结论"
                model: [{label:"结论不限",value:""}, {label:"有结论",value:"present"},
                        {label:"无结论",value:"missing"}]
                textRole: "label"; valueRole: "value"
                onActivated: bar.apply()
            }
            Label {
                Layout.columnSpan: 3
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                text: bar.invalidDuration ? "最小处理时长不能大于最大值" : "处理时长范围 · 分钟，0 表示不限"
                color: bar.invalidDuration ? "#ce4638" : palette.text
                font.pixelSize: 12
            }
        }
    }
    Flickable {
        Layout.fillWidth: true
        Layout.preferredHeight: 36
        visible: chips.count > 0
        clip: true
        contentWidth: chipRow.width
        contentHeight: height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }
        Row {
            id: chipRow
            spacing: 6
            Repeater {
                id: chips
                model: bar.conditions()
                delegate: QuietButton {
                    required property var modelData
                    width: Math.min(240, implicitWidth)
                    height: 28
                    text: modelData.label + "  ×"
                    ToolTip.visible: hovered
                    ToolTip.text: "移除 " + modelData.label
                    onClicked: { modelData.clear(); bar.apply() }
                }
            }
        }
    }
}
