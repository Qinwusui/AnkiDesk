import QtQuick

Rectangle {
    id: dialog
    readonly property var win: rootController
    readonly property var device: win.remarkTarget || ({})
    property bool failed: false
    function resetFocus() {
        field.text = win.remarks[device.id] || ""
        field.forceActiveFocus()
        field.selectAll()
    }
    function save() {
        if (!device.id || !win.remarkOwner || field.inputMethodComposing) return
        const value = field.text.trim()
        if (!bridge.saveDeviceRemark(win.remarkOwner, device.id, value)) {
            failed = true
            return
        }
        win.remarks = bridge.readDeviceRemarks(win.remarkOwner)
        win.remarkId = ""
    }
    color: "#52132E43"
    Keys.onEscapePressed: win.remarkId = ""
    MouseArea { anchors.fill: parent; onClicked: win.remarkId = "" }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 420); height: 240; radius: 20; color: "#F8FDFF"
        MouseArea { anchors.fill: parent }
        Label { x: 26; y: 22; text: "编辑设备备注"; font.pixelSize: 20; font.bold: true }
        Label {
            x: 26; y: 54; width: parent.width - 52; font.pixelSize: 13; color: win.muted
            text: [device.name, win.deviceSuffix(device)].filter(Boolean).join(" · ")
        }
        Rectangle {
            x: 26; y: 84; width: parent.width - 52; height: 40; radius: 10; color: "white"
            border.width: field.activeFocus ? 2 : 1; border.color: field.activeFocus ? win.teal : "#D0DFE7"
            Label { x: 14; height: parent.height; text: "输入备注"; color: win.muted; visible: !field.displayText.length }
            TextInput {
                id: field; objectName: "remarkInput"; Accessible.name: "设备备注"
                anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
                verticalAlignment: TextInput.AlignVCenter; selectByMouse: true
                font.pixelSize: 15; color: win.ink; clip: true; maximumLength: 40
                onTextChanged: dialog.failed = false
                onAccepted: dialog.save()
            }
        }
        Label {
            x: 26; y: 136; width: parent.width - 52; font.pixelSize: 12; color: dialog.failed ? win.danger : win.muted
            text: dialog.failed ? "无法保存备注，请检查输入后重试。" : "仅保存在本机，留空保存可恢复原名。"
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 26; bottomMargin: 22 } spacing: 10
            Action { objectName: "cancelRemark"; label: "取消"; onClicked: win.remarkId = "" }
            Action { objectName: "saveRemark"; label: "保存"; filled: true; onClicked: dialog.save() }
        }
    }
}
