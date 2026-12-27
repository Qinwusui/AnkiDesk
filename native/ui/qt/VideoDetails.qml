import QtQuick

Rectangle {
    readonly property var win: rootController
    readonly property bool multiple: win.screenStats.length > 0
    function resetFocus() {
        hideInfo.forceActiveFocus()
    }
    id: infoSession; color: "#52132E43"
    Keys.onEscapePressed: win.metricsSession = ""
    MouseArea { anchors.fill: parent; onClicked: win.metricsSession = "" }
    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width-48,580); height: 318; radius: 20; color: "#F8FDFF"
        MouseArea { anchors.fill: parent }
        Label { x:24; y:24; width: parent.width-48; font.pixelSize:20; font.bold:true; text: (win.desktop.holding ? "正在恢复" : "连接详情") + "   ·   " + win.desktopPeer }
        Column {
            visible: infoSession.multiple
            x:24; y:66; width:parent.width-48; spacing:5
            Label {
                width:parent.width; height:26; color:win.teal; font.weight:Font.DemiBold
                text: infoSession.multiple ? win.modeNames[win.desktop.qualityMode || 0] + "  ·  H.264 " +
                    (win.desktop.host ? "编码" : "解码") + (win.desktop.metrics.rtt >= 0 ? "  ·  RTT " + win.desktop.metrics.rtt + " ms" : "") : ""
            }
            Repeater {
                model: win.screenStats.length
                delegate: Row {
                    required property int index
                    width: parent.width; height:32
                    Label { width:75; height:32; font.weight:Font.DemiBold; text:"屏幕 " + (index + 1) }
                    Label { objectName: "screenStats" + index; width:parent.width-75; height:32; text:win.describeScreen(index) }
                }
            }
        }
        Label { visible: !infoSession.multiple; objectName: "videoDetails"; x:24; y:73; width:parent.width-48; text: win.describeVideo(); wrapMode: Text.WordWrap; elide: Text.ElideNone }
        Label { visible: !infoSession.multiple; objectName:"qualityDetails"; x:24; y:128; width:parent.width-48; text:win.qualityDetails(); color:win.teal; wrapMode: Text.WordWrap; elide:Text.ElideNone }
        Label { visible: !infoSession.multiple; objectName:"codecDetails"; x:24; y:186; width:parent.width-48; color:win.teal; text:win.codecDetails() }
        Label { x:24; y:218; width: parent.width-48; font.pixelSize:13; color:win.muted; text:"显示实际媒体计数，RTT 是往返时间，不是端到端画面延迟。" }
        Action { id:hideInfo;objectName: "hideVideoDetails"; x: parent.width-116; y:258; label:"关闭"; onClicked:win.metricsSession="" }
    }
}
