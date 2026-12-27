import QtQuick

Rectangle {
    id: dialog
    readonly property var win: rootController
    property bool remember: false
    readonly property var target: win.passwordTarget || ({})
    function resetFocus() {
        remember = false
        pwdInput.text = ""
        pwdInput.forceActiveFocus()
    }
    function submit() {
        if (!pwdInput.text.length || !win.localId) return
        const val = pwdInput.text
        const rem = remember
        const t = target
        pwdInput.text = ""
        win.passwordTarget = null
        if (t.connectCode)
            bridge.connectByCode(win.localId, t.connectCode, val, rem)
        else
            bridge.connectDevice(win.localId, t.peer, val, rem)
    }
    color: "#52132E43"
    Keys.onEscapePressed: win.passwordTarget = null
    MouseArea { anchors.fill: parent; onClicked: win.passwordTarget = null }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 420); height: 256; radius: 20; color: "#F8FDFF"
        MouseArea { anchors.fill: parent }
        Label { x: 26; y: 22; text: "输入远端连接密码"; font.pixelSize: 20; font.bold: true }
        Label {
            x: 26; y: 54; width: parent.width - 52; font.pixelSize: 13; color: win.muted
            text: target.peerName ? target.peerName : (target.connectCode ? win.formatCode(target.connectCode) : target.peer || "")
        }
        Label {
            objectName: "passwordHint"
            x: 26; y: 78; width: parent.width - 52; font.pixelSize: 12
            visible: !!target.cleared || !!target.failed
            color: win.danger
            text: target.cleared ? "已保存的密码已失效，请重新输入。" : "密码验证失败，请检查后重试。"
        }
        Rectangle {
            x: 26; y: 106; width: parent.width - 52; height: 40; radius: 10; color: "white"
            border.width: pwdInput.activeFocus ? 2 : 1; border.color: pwdInput.activeFocus ? win.teal : "#D0DFE7"
            Label { x: 14; height: parent.height; text: "请输入连接密码"; color: win.muted; visible: pwdInput.text.length === 0 }
            TextInput {
                id: pwdInput; objectName: "promptPassword"
                anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
                verticalAlignment: TextInput.AlignVCenter; echoMode: TextInput.Password
                font.pixelSize: 15; color: win.ink; clip: true; maximumLength: 512
                Keys.onReturnPressed: dialog.submit()
            }
        }
        Rectangle {
            objectName: "rememberPassword"
            x: 26; y: 158; width: 170; height: 28; color: "transparent"
            Accessible.role: Accessible.CheckBox; Accessible.checked: dialog.remember; Accessible.name: "记住此设备密码"
            Row {
                anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Rectangle {
                    width: 18; height: 18; radius: 5
                    color: dialog.remember ? win.teal : "white"
                    border.color: dialog.remember ? win.teal : "#A6B9C6"; border.width: 1.5
                    Label { anchors.centerIn: parent; visible: dialog.remember; text: "✓"; color: "white"; font.pixelSize: 12; font.bold: true }
                }
                Label { text: "记住此设备密码"; font.pixelSize: 13; color: win.ink }
            }
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: dialog.remember = !dialog.remember }
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 26; bottomMargin: 22 } spacing: 10
            Action { objectName: "cancelPassword"; label: "取消"; onClicked: win.passwordTarget = null }
            Action {
                objectName: "submitPassword"; label: "连接"; filled: true
                enabled: pwdInput.text.length > 0; opacity: enabled ? 1 : 0.45
                onClicked: dialog.submit()
            }
        }
    }
}
