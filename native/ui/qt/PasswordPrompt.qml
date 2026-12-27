import QtQuick

Rectangle {
    id: dialog
    readonly property var win: rootController
    property bool remember: false
    property bool showPwd: false
    readonly property var target: win.passwordTarget || ({})
    function resetFocus() {
        remember = false
        showPwd = false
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
    color: win.cScrim
    Keys.onEscapePressed: win.passwordTarget = null
    MouseArea { anchors.fill: parent; onClicked: win.passwordTarget = null }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 412); height: 256; radius: 16
        color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: "lock"; glyphColor: win.teal; width: 16; height: 16; anchors.verticalCenter: parent.verticalCenter }
            Label { text: "输入远端连接密码"; font.pixelSize: 17; font.bold: true; color: win.ink }
        }
        Label {
            x: 24; y: 50; width: parent.width - 48; font.pixelSize: 12; color: win.muted
            text: target.peerName ? target.peerName : (target.connectCode ? win.formatCode(target.connectCode) : target.peer || "")
        }
        Rectangle {
            visible: !!target.cleared || !!target.failed
            x: 24; y: 74; width: parent.width - 48; height: 26; radius: 6
            color: win.cDangerTint; border.width: 1; border.color: win.cDangerBorder
            Label {
                objectName: "passwordHint"
                x: 10; width: parent.width - 20; height: parent.height; font.pixelSize: 11; color: win.danger
                text: target.cleared ? "已保存的密码已失效，请重新输入。" : "密码验证失败，请检查后重试。"
            }
        }
        Item {
            x: 24; y: 108; width: parent.width - 48; height: 38
            Rectangle {
                anchors.fill: parent; radius: 8; color: win.cInput
                border.width: pwdInput.activeFocus ? 2 : 1; border.color: pwdInput.activeFocus ? win.teal : win.cBorder
                Label { x: 12; height: parent.height; text: "请输入连接密码"; color: win.cMuted2; visible: pwdInput.text.length === 0 }
                TextInput {
                    id: pwdInput; objectName: "promptPassword"
                    anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 40
                    verticalAlignment: TextInput.AlignVCenter
                    echoMode: dialog.showPwd ? TextInput.Normal : TextInput.Password
                    font.pixelSize: 13; color: win.ink; clip: true; maximumLength: 512
                    Keys.onReturnPressed: dialog.submit()
                }
            }
            Action {
                anchors.right: parent.right; anchors.rightMargin: 5; anchors.verticalCenter: parent.verticalCenter
                width: 28; height: 28; iconOnly: true; iconName: dialog.showPwd ? "eyeOff" : "eye"; iconSize: 14
                label: dialog.showPwd ? "隐藏密码" : "显示密码"
                onClicked: dialog.showPwd = !dialog.showPwd
            }
        }
        Rectangle {
            objectName: "rememberPassword"
            x: 24; y: 158; width: 170; height: 26; color: "transparent"
            Accessible.role: Accessible.CheckBox; Accessible.checked: dialog.remember; Accessible.name: "记住此设备密码"
            Row {
                anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Rectangle {
                    width: 16; height: 16; radius: 4
                    color: dialog.remember ? win.teal : win.cInput
                    border.color: dialog.remember ? win.teal : win.cBorderStrong; border.width: 1.5
                    IconGlyph { anchors.centerIn: parent; visible: dialog.remember; iconName: "check"; glyphColor: win.cOnAccent; width: 11; height: 11 }
                }
                Label { text: "记住此设备密码"; font.pixelSize: 12; color: win.ink }
            }
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: dialog.remember = !dialog.remember }
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 20 } spacing: 8
            Action { objectName: "cancelPassword"; width: 72; height: 32; label: "取消"; onClicked: win.passwordTarget = null }
            Action {
                objectName: "submitPassword"; width: 84; height: 32; iconName: "connect"; iconSize: 13; label: "连接"; filled: true
                enabled: pwdInput.text.length > 0; opacity: enabled ? 1 : 0.45
                onClicked: dialog.submit()
            }
        }
    }
}
