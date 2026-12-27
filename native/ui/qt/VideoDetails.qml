import QtQuick

Rectangle {
    readonly property var win: rootController
    readonly property bool multiple: win.screenStats.length > 0
    function resetFocus() { hideInfo.forceActiveFocus() }
    id: infoSession
    color: win.cScrim
    Keys.onEscapePressed: win.metricsSession = ""
    MouseArea { anchors.fill: parent; onClicked: win.metricsSession = "" }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 560); height: 308; radius: 16
        color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: "activity"; glyphColor: win.teal; width: 17; height: 17; anchors.verticalCenter: parent.verticalCenter }
            Label {
                width: 460; font.pixelSize: 17; font.bold: true; color: win.ink
                text: (win.desktop.holding ? "正在恢复" : "连接详情") + " · " + win.desktopPeer
            }
        }
        Rectangle {
            x: 24; y: 58; width: parent.width - 48; height: 164; radius: 10
            color: win.cInput; border.width: 1; border.color: win.cBorder
            Column {
                visible: infoSession.multiple
                anchors.fill: parent; anchors.margins: 14; spacing: 6
                Label {
                    width: parent.width; height: 24; color: win.teal; font.weight: Font.DemiBold
                    text: infoSession.multiple ? win.modeNames[win.desktop.qualityMode || 0] + " · H.264 " +
                        (win.desktop.host ? "编码" : "解码") + (win.desktop.metrics.rtt >= 0 ? " · RTT " + win.desktop.metrics.rtt + " ms" : "") : ""
                }
                Repeater {
                    model: win.screenStats.length
                    delegate: Row {
                        required property int index
                        width: parent.width; height: 28
                        Label { width: 68; height: 28; font.weight: Font.DemiBold; color: win.ink; text: "屏幕 " + (index + 1) }
                        Label { objectName: "screenStats" + index; width: parent.width - 68; height: 28; color: win.muted; text: win.describeScreen(index) }
                    }
                }
            }
            Column {
                visible: !infoSession.multiple
                anchors.fill: parent; anchors.margins: 14; spacing: 10
                Label { objectName: "videoDetails"; width: parent.width; color: win.ink; text: win.describeVideo(); wrapMode: Text.WordWrap; elide: Text.ElideNone }
                Label { objectName: "qualityDetails"; width: parent.width; color: win.teal; text: win.qualityDetails(); wrapMode: Text.WordWrap; elide: Text.ElideNone }
                Label { objectName: "codecDetails"; width: parent.width; color: win.teal; text: win.codecDetails() }
            }
        }
        Label { x: 24; y: 232; width: parent.width - 48; font.pixelSize: 11; color: win.cMuted2; text: "显示实际媒体计数，RTT 是往返时间，不是端到端画面延迟。" }
        Action { id: hideInfo; objectName: "hideVideoDetails"; anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.rightMargin: 24; anchors.bottomMargin: 18; width: 78; height: 32; filled: true; label: "关闭"; onClicked: win.metricsSession = "" }
    }
}
