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
    color: win.cScrim
    Keys.onEscapePressed: win.remarkId = ""
    MouseArea { anchors.fill: parent; onClicked: win.remarkId = "" }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 400); height: 228; radius: 16
        color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: "pencil"; glyphColor: win.teal; width: 16; height: 16; anchors.verticalCenter: parent.verticalCenter }
            Label { text: "编辑设备备注"; font.pixelSize: 17; font.bold: true; color: win.ink }
        }
        Label {
            x: 24; y: 50; width: parent.width - 48; font.pixelSize: 12; color: win.muted
            text: [device.name, win.deviceSuffix(device)].filter(Boolean).join(" · ")
        }
        Rectangle {
            x: 24; y: 78; width: parent.width - 48; height: 38; radius: 8; color: win.cInput
            border.width: field.activeFocus ? 2 : 1; border.color: field.activeFocus ? win.teal : win.cBorder
            Label { x: 12; height: parent.height; text: "输入备注"; color: win.cMuted2; visible: !field.displayText.length }
            TextInput {
                id: field; objectName: "remarkInput"; Accessible.name: "设备备注"
                anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                verticalAlignment: TextInput.AlignVCenter; selectByMouse: true
                font.pixelSize: 13; color: win.ink; clip: true; maximumLength: 40
                onTextChanged: dialog.failed = false
                onAccepted: dialog.save()
            }
        }
        Label {
            x: 24; y: 126; width: parent.width - 48; font.pixelSize: 11; color: dialog.failed ? win.danger : win.muted
            text: dialog.failed ? "无法保存备注，请检查输入后重试。" : "仅保存在本机，留空保存可恢复原名。"
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 20 } spacing: 8
            Action { objectName: "cancelRemark"; width: 72; height: 32; label: "取消"; onClicked: win.remarkId = "" }
            Action { objectName: "saveRemark"; width: 82; height: 32; iconName: "check"; iconSize: 13; label: "保存"; filled: true; onClicked: dialog.save() }
        }
    }
}
