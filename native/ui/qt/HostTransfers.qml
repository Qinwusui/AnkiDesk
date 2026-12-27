import QtQuick

Rectangle {
    id: dialog
    readonly property var win: rootController
    readonly property var job: win.jobs.find(j => j.peer === win.desktop.peer)
    readonly property bool ready: win.hostTransferOpen && !win.desktop.holding && win.snapshot.status === "online"
    readonly property bool busy: !!job && !["complete", "failed", "cancelled", "interrupted", "declined"].includes(job.phase)
    function dismiss() { win.hostTransferSession = "" }
    function resetFocus() { closeButton.forceActiveFocus() }
    objectName: "hostTransfers"
    color: win.cScrim
    Keys.onEscapePressed: dismiss()
    MouseArea { anchors.fill: parent; onClicked: dialog.dismiss() }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(436, parent.width - 40); height: 240
        color: win.cSurface; radius: 16; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: "transfer"; glyphColor: win.teal; width: 17; height: 17; anchors.verticalCenter: parent.verticalCenter }
            Label { text: "文件传输"; font.pixelSize: 17; font.bold: true; color: win.ink }
        }
        Label { x: 24; y: 50; width: parent.width - 48; font.pixelSize: 12; color: win.muted; text: "当前连接 · " + win.desktopPeer }
        Rectangle {
            x: 24; y: 80; width: parent.width - 48; height: 70; radius: 10; color: win.cInput; border.width: 1; border.color: win.cBorder
            Label {
                x: 12; y: 12; width: parent.width - 24; font.weight: Font.DemiBold; color: win.ink
                text: !dialog.ready ? "等待网络恢复" : !dialog.job ? "暂无传输任务" :
                      (dialog.job.sender ? "发送" : "接收") + " · " + (dialog.job.name || "文件批次")
            }
            Label {
                x: 12; y: 38; width: parent.width - 24; font.pixelSize: 12; color: win.muted
                text: win.selectionError ? "文件选择无效，请重新选择" : !dialog.job ? "仅发送你在文件选择器中确认的项目。" :
                      win.task.peer === win.desktop.peer ? win.progressText() : "请在主窗口中查看传输进度。"
            }
        }
        Row {
            x: 24; y: 176; spacing: 8
            Action {
                objectName: "hostSendFile"; width: 102; height: 32; filled: true; iconName: "fileUp"; iconSize: 14; label: "发送文件"
                enabled: dialog.ready && !dialog.busy; opacity: enabled ? 1 : 0.5
                onClicked: if (enabled) bridge.sendFile(win.localId, win.desktop.peer, win.nextFileRate, false)
            }
            Action {
                width: 112; height: 32; iconName: "folderUp"; iconSize: 14; label: "发送文件夹"
                enabled: dialog.ready && !dialog.busy; opacity: enabled ? 1 : 0.5
                onClicked: if (enabled) bridge.sendFile(win.localId, win.desktop.peer, win.nextFileRate, true)
            }
        }
        Action {
            id: closeButton; objectName: "closeHostTransfers"; anchors.right: parent.right; anchors.rightMargin: 24
            y: 176; width: 82; height: 32; label: dialog.busy ? "查看任务" : "关闭"
            onClicked: {
                if (dialog.busy && dialog.ready) bridge.selectFile(win.desktop.peer)
                dialog.dismiss()
            }
        }
    }
}
