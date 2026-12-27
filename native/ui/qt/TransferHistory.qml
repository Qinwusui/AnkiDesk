import QtQuick

Rectangle {
    readonly property var win: rootController
    function resetFocus() {
        closeHistoryButton.forceActiveFocus()
    }
    id: historyDialog; color:"#52132E43"
    property string confirmingHead: ""
    readonly property var rows: win.historyOpen ? (win.snapshot.fileHistory || []) : []
    readonly property string head: rows.length ? rows[0].id : ""
    onHeadChanged: confirmingHead = ""
    Keys.onEscapePressed: win.closeHistory()
    MouseArea { anchors.fill: parent; onClicked:win.closeHistory() }
    Rectangle {
        width: Math.min(632, parent.width-48); height: Math.min(492,parent.height-36); anchors.centerIn: parent
        radius:20; color:"#F8FDFF"
        MouseArea { anchors.fill:parent }
        Label { x:24; y:20; text:"传输记录"; font.bold:true; font.pixelSize:22 }
        Label { objectName: "historyNotice"; x:24; y:61; width: parent.width-48; font.pixelSize:13
            text: win.snapshot.historySaveFailed ? "移除失败，记录已保留。请检查本机存储后重试。" :
                  "仅保留本机最近 32 条。移除记录不会删除文件或取消任务。"
            color: win.snapshot.historySaveFailed ? "#B44030" : win.muted }
        Label { anchors.centerIn:parent; visible: !historyDialog.rows.length; color:win.muted
            text: win.snapshot.fileHistory ? "暂无传输记录" : "正在读取本机记录…" }
        ListView {
            id: historyList; objectName:"historyList"; model:historyDialog.rows; clip:true; spacing:6
            x:20; y:98; width:parent.width-40; height:parent.height-180; boundsBehavior:Flickable.StopAtBounds
            delegate: Rectangle {
                required property var modelData
                width:historyList.width; height:72; radius:10; color:"#EAF4F7"
                readonly property var peer: win.snapshot.devices.find(d => d.id === modelData.peer)
                readonly property var states: ({ complete:"已完成",cancelled:"已取消",failed:"失败",declined:"已拒绝","auth-failed":"身份验证失败",interrupted:"中断" })
                Label { x:12; y:10; width:parent.width-110; font.bold:true
                    text:(modelData.sender ? "发送" : "接收") + " · " + (modelData.name || "文件批次") + "   ·   " + parent.states[modelData.phase] }
                Label { x:12; y:40; width:parent.width-110; font.pixelSize:13; color:win.muted
                    text: Qt.formatDateTime(new Date(modelData.at), "MM-dd hh:mm") + "   ·   " + (parent.peer?.name || modelData.peer.slice(-8)) +
                        (modelData.count ? "   ·   " + modelData.count + " 项 / " + win.amount(modelData.total) : "") }
                Action { anchors.right:parent.right; anchors.rightMargin:12; anchors.verticalCenter:parent.verticalCenter
                    width:72; label:"移除"; onClicked: if (win.historyOpen) bridge.removeHistory(win.historyOwner,modelData.id,false) }
            }
        }
        Row { anchors {right:parent.right;bottom:parent.bottom;rightMargin:22;bottomMargin:20} spacing:10
            Action { objectName:"clearHistory"; visible:!!historyDialog.head; width:122
                label: historyDialog.confirmingHead ? "确认清空" : "清空记录"
                onClicked: if (win.historyOpen && historyDialog.head) {
                    if (historyDialog.confirmingHead !== historyDialog.head) {
                        historyDialog.confirmingHead = historyDialog.head
                        closeHistoryButton.forceActiveFocus()
                    } else {
                        bridge.removeHistory(win.historyOwner,historyDialog.head,true)
                        historyDialog.confirmingHead = ""
                    }
                }
            }
            Action { id:closeHistoryButton; objectName:"closeHistory"; label:"关闭"; filled:true; onClicked:win.closeHistory() }
        }
    }
}
