import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var client
    readonly property bool connected: !!client.sessionLabel
    readonly property bool ready: connected || (!!address.text.trim() && !!key.text.trim() &&
        (!address.text.trim().toLowerCase().startsWith("http:") || allowHttp.checked))
    function clear() {
        address.clear()
        key.clear()
        allowHttp.checked = false
        keep.checked = false
    }
    function login() {
        client.login(address.text, key.text, allowHttp.checked, keep.checked)
        key.clear()
    }
    RowLayout {
        visible: root.connected
        Layout.fillWidth: true
        Label {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: root.client.sessionLabel
            wrapMode: Text.WrapAnywhere
        }
        Button { text: "断开"; onClicked: { root.client.logout(); root.clear() } }
    }
    TextField {
        id: address
        visible: !root.connected
        Layout.fillWidth: true
        placeholderText: "Relay 服务地址，例如 https://relay.example.org"
        onTextChanged: { allowHttp.checked = false; key.clear() }
    }
    TextField {
        id: key
        visible: !root.connected
        Layout.fillWidth: true
        echoMode: TextInput.Password
        placeholderText: "成员密钥（仅在内存中使用）"
    }
    CheckBox {
        id: allowHttp
        visible: !root.connected && address.text.trim().toLowerCase().startsWith("http:")
        text: "我确认使用 HTTP，密钥及材料将明文传输"
    }
    CheckBox {
        id: keep
        visible: !root.connected
        text: "本次运行复用连接，每 5 分钟刷新待办。切换工作区或退出时断开"
    }
}
