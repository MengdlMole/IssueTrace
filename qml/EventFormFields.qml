import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    Layout.minimumWidth: 0
    required property var controller
    property var values: ({})
    property bool enableDescriptionImages: false
    property bool compact: false
    property bool showMetadata: true
    readonly property int fieldLabelHeight: 22
    signal submitQuick(bool startNow)
    function quickKey(event, composing) {
        if (!compact || composing || !(event.modifiers & Qt.ControlModifier) ||
            (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)) return
        event.accepted = true
        if (!event.isAutoRepeat && value("title").trim()) submitQuick(!!(event.modifiers & Qt.ShiftModifier))
    }
    signal fieldEdited(string fieldId, var value)
    signal descriptionImagePasteRequested()
    signal descriptionImageDropped(url source)

    function value(fieldId) {
        const current = values && values[fieldId] !== undefined ? values[fieldId] : ""
        return current === undefined || current === null ? "" : current
    }
    function focusTitle() { titleInput.forceActiveFocus() }

    spacing: compact ? 9 : 12

    Label {
        text: "事件 *"
        font.bold: true
        Layout.preferredHeight: root.fieldLabelHeight
        verticalAlignment: Text.AlignVCenter
    }
    TextArea {
        id: titleInput
        objectName: "event-form-title"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: root.compact ? 88 : 82
        Layout.minimumHeight: Layout.preferredHeight
        Layout.maximumHeight: Layout.preferredHeight
        text: root.value("title")
        wrapMode: TextEdit.Wrap
        placeholderText: "简明描述事件"
        Keys.onPressed: event => root.quickKey(event, titleInput.inputMethodComposing)
        onTextChanged: if (activeFocus) root.fieldEdited("title", text)
    }

    Label {
        text: "事件描述"
        font.bold: true
        Layout.preferredHeight: root.fieldLabelHeight
        verticalAlignment: Text.AlignVCenter
    }
    ScrollView {
        id: descriptionScroll
        objectName: "event-form-description-container"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: root.compact ? 105 : 125
        Layout.minimumHeight: Layout.preferredHeight
        Layout.maximumHeight: Layout.preferredHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical.policy: ScrollBar.AsNeeded
        TextArea {
            id: descriptionInput
            objectName: "event-form-description"
            width: descriptionScroll.availableWidth
            text: root.value("original_problem")
            wrapMode: TextEdit.Wrap
            placeholderText: root.enableDescriptionImages
                ? "记录原始描述；可直接粘贴截图或把图片拖到这里"
                : "记录收到事件时的原始描述（选填）"
            onTextChanged: if (activeFocus)
                root.fieldEdited("original_problem", text)
            Keys.onPressed: function(event) {
                root.quickKey(event, inputMethodComposing)
                if (root.enableDescriptionImages &&
                        event.matches(StandardKey.Paste) &&
                        root.controller.clipboardHasImage()) {
                    root.descriptionImagePasteRequested()
                    event.accepted = true
                }
            }
            DropArea {
                anchors.fill: parent
                enabled: root.enableDescriptionImages
                onDropped: function(drop) {
                    if (drop.hasUrls && drop.urls.length > 0)
                        root.descriptionImageDropped(drop.urls[0])
                }
            }
        }
    }

    EventMetadataFields {
        visible: root.showMetadata
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        controller: root.controller
        values: root.values
        compact: root.compact
        onFieldEdited: (fieldId, value) => root.fieldEdited(fieldId, value)
    }
}
