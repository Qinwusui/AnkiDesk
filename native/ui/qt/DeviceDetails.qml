import QtQuick

Rectangle {
    readonly property var win: rootController
    function resetFocus() { closeDetails.forceActiveFocus() }
    id: details; color: "#52132E43"
    MouseArea { anchors.fill: parent; onClicked: win.closeDetail() }
    Keys.onEscapePressed: win.closeDetail()
    readonly property bool hasSavedPwd: win.savedPeers.includes(win.detailId)

    Rectangle {
        width: Math.min(460, parent.width - 48); height: 268; anchors.centerIn: parent
        radius: 20; color: "#F8FDFF"; border.color: "white"
        MouseArea { anchors.fill: parent }
        Label { x: 26; y: 22; text: win.confirming ? "确认撤销此设备？" : "设备详情"; font.pixelSize: 21; font.bold: true }
        Label { x: 26; y: 62; width: parent.width - 52; font.pixelSize: 16; color: win.teal; font.weight: Font.DemiBold
            text: win.remarks[win.detailId] ? win.remarks[win.detailId] + " · " + win.detail.name : win.detail.name || "" }
        Label { x: 26; y: 92; width: parent.width - 52; text: win.detail.id || ""; color: win.muted; font.pixelSize: 12 }
        Label { x: 26; y: 120; width: parent.width - 52; font.pixelSize: 13
            text: [win.detail.platform, win.deviceSuffix(win.detail), win.detail.local ? "本机" : "", win.seenAt(win.detail)].filter(Boolean).join(" · ") }
        Label {
            x: 26; y: 154; width: parent.width - 52; wrapMode: Text.WordWrap; elide: Text.ElideNone; font.pixelSize: 13
            color: win.confirming ? win.danger : win.muted
            text: win.confirming ? "该设备将被移出此账号，正在进行的连接也会断开。本操作无法撤销。"
                : win.detail.local ? "本机连接码与密码请在首页和设置中管理。"
                : "可直接点击设备卡片上的「连接」或将文件拖至卡片发送。"
        }
        Action {
            objectName: "forgetSavedPassword"; visible: !win.detail.local && !win.confirming && details.hasSavedPwd
            x: 26; anchors.bottom: parent.bottom; anchors.bottomMargin: 22
            width: 136; height: 34; label: "清除已记住密码"
            onClicked: bridge.forgetSavedPassword(win.localId, win.detailId)
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 26; bottomMargin: 22 } spacing: 10
            Action { id: closeDetails; objectName: "closeDetails"; height: 34; label: win.confirming ? "取消" : "关闭"; onClicked: win.closeDetail() }
            Action {
                objectName: "prepareRevoke"; visible: !win.detail.local && !win.confirming; height: 34; width: 102; danger: true
                label: "撤销设备"
                onClicked: bridge.deviceAction("prepare-revoke", win.detailId, "")
            }
            Action {
                objectName: "confirmRevoke"; visible: !win.detail.local && win.confirming; height: 34; width: 102; danger: true; filled: true
                label: "确认撤销"
                onClicked: { bridge.deviceAction("confirm-revoke", win.detailId, win.snapshot.revoke.nonce); win.detailId = "" }
            }
        }
    }
}
