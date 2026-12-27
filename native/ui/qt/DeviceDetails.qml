import QtQuick

Rectangle {
    readonly property var win: rootController
    function resetFocus() { closeDetails.forceActiveFocus() }
    id: details
    color: win.cScrim
    Keys.onEscapePressed: win.closeDetail()
    MouseArea { anchors.fill: parent; onClicked: win.closeDetail() }
    readonly property bool hasSavedPwd: win.savedPeers.includes(win.detailId)

    Rectangle {
        width: Math.min(460, parent.width - 48); height: 274; anchors.centerIn: parent
        radius: 16; color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: win.detail.platform || "info"; glyphColor: win.teal; width: 18; height: 18; anchors.verticalCenter: parent.verticalCenter }
            Label { text: win.confirming ? "确认撤销此设备？" : "设备详情"; font.pixelSize: 17; font.bold: true; color: win.ink }
        }
        Rectangle {
            x: 24; y: 54; width: parent.width - 48; height: 82; radius: 10
            color: win.cInput; border.width: 1; border.color: win.cBorder
            Label {
                x: 12; y: 10; width: parent.width - 24; font.pixelSize: 14; color: win.teal; font.weight: Font.DemiBold
                text: win.remarks[win.detailId] ? win.remarks[win.detailId] + " · " + win.detail.name : win.detail.name || ""
            }
            Label {
                x: 12; y: 34; width: parent.width - 24; text: win.detail.id || ""; color: win.cMuted2; font.pixelSize: 11
                font.family: Qt.platform.os === "osx" ? "Menlo" : "Consolas"
            }
            Label {
                x: 12; y: 56; width: parent.width - 24; font.pixelSize: 12; color: win.muted
                text: [win.detail.platform, win.deviceSuffix(win.detail), win.detail.local ? "本机" : "", win.seenAt(win.detail)].filter(Boolean).join(" · ")
            }
        }
        Label {
            x: 24; y: 150; width: parent.width - 48; wrapMode: Text.WordWrap; elide: Text.ElideNone; font.pixelSize: 12
            color: win.confirming ? win.danger : win.muted
            text: win.confirming ? "该设备将被移出此账号，正在进行的连接也会断开。本操作无法撤销。"
                : win.detail.local ? "本机连接码与密码请在首页和设置中管理。"
                : "可直接点击设备卡片上的「连接」或将文件拖至卡片发送。"
        }
        Action {
            objectName: "forgetSavedPassword"; visible: !win.detail.local && !win.confirming && details.hasSavedPwd
            x: 24; anchors.bottom: parent.bottom; anchors.bottomMargin: 20
            width: 34; height: 32; iconOnly: true; iconName: "unlock"; iconSize: 15; danger: true
            label: "清除已记住密码"; tipText: "清除已记住密码"
            onClicked: bridge.forgetSavedPassword(win.localId, win.detailId)
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 20 } spacing: 8
            Action { id: closeDetails; objectName: "closeDetails"; width: 74; height: 32; label: win.confirming ? "取消" : "关闭"; onClicked: win.closeDetail() }
            Action {
                objectName: "prepareRevoke"; visible: !win.detail.local && !win.confirming; height: 32; width: 98; danger: true
                iconName: "trash"; iconSize: 13; label: "撤销设备"
                onClicked: bridge.deviceAction("prepare-revoke", win.detailId, "")
            }
            Action {
                objectName: "confirmRevoke"; visible: !win.detail.local && win.confirming; height: 32; width: 102; danger: true; filled: true
                iconName: "trash"; iconSize: 13; label: "确认撤销"
                onClicked: { bridge.deviceAction("confirm-revoke", win.detailId, win.snapshot.revoke.nonce); win.detailId = "" }
            }
        }
    }
}
