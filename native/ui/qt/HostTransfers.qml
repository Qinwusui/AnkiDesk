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
    color: "#52132E43"
    Keys.onEscapePressed: dismiss()
    MouseArea { anchors.fill: parent; onClicked: dialog.dismiss() }
    Rectangle {
        anchors.centerIn: parent; width: Math.min(444, parent.width - 40); height: 244
        color: "#F4F9FB"; radius: 18; border.color: "white"
        MouseArea { anchors.fill: parent }
        Label { x: 24; y: 20; text: "文件传输"; font.pixelSize: 19; font.bold: true }
        Label { x: 24; y: 56; width: parent.width - 48; color: win.muted; text: "当前连接  ·  " + win.desktopPeer }
        Rectangle {
            x: 24; y: 88; width: parent.width - 48; height: 70; radius: 10; color: "white"
            Label {
                x: 12; y: 9; width: parent.width - 24; font.weight: Font.DemiBold
                text: !dialog.ready ? "等待网络恢复" : !dialog.job ? "暂无传输任务" :
                      (dialog.job.sender ? "发送" : "接收") + "  ·  " + (dialog.job.name || "文件批次")
            }
            Label {
                x: 12; y: 37; width: parent.width - 24; font.pixelSize: 13; color: win.muted
                text: win.selectionError ? "文件选择无效，请重新选择" : !dialog.job ? "仅发送你在文件选择器中确认的项目。" :
                      win.task.peer === win.desktop.peer ? win.progressText() : "请在主窗口中查看传输进度。"
            }
        }
        Row {
            x: 24; y: 180; spacing: 10
            Action {
                objectName: "hostSendFile"; width: 110; filled: true; label: "发送文件"
                enabled: dialog.ready && !dialog.busy; opacity: enabled ? 1 : 0.5
                onClicked: if (enabled) bridge.sendFile(win.localId, win.desktop.peer, win.nextFileRate, false)
            }
            Action {
                width: 110; label: "发送文件夹"; enabled: dialog.ready && !dialog.busy; opacity: enabled ? 1 : 0.5
                onClicked: if (enabled) bridge.sendFile(win.localId, win.desktop.peer, win.nextFileRate, true)
            }
        }
        Action {
            id: closeButton; objectName: "closeHostTransfers"; anchors.right: parent.right; anchors.rightMargin: 24
            y: 180; label: dialog.busy ? "查看任务" : "关闭"
            onClicked: {
                if (dialog.busy && dialog.ready) bridge.selectFile(win.desktop.peer)
                dialog.dismiss()
            }
        }
    }
}
