import QtQuick

Rectangle {
    readonly property var win: rootController
    function resetFocus() { dismissSource.forceActiveFocus() }
    id: sourceDialog
    color: win.cScrim
    property bool invalid: false
    readonly property var files: win.sourceDraft?.files || []
    readonly property int roots: win.sourceDraft?.roots || 0
    Keys.onEscapePressed: win.sourceDraft = null
    function append(kind) {
        const d = win.sourceDraft
        if (!win.sourceOpen || !d) return
        const selected = kind === "paste" ? bridge.draftClipboard() : bridge.sourceFiles(kind === "folder")
        if (!win.sourceOpen || d !== win.sourceDraft || !selected.length) return
        const next = d.files.concat(Array.from(selected))
        invalid = next.length > roots || next.some((path, i) => next.indexOf(path) !== i)
        if (!invalid) win.sourceDraft = Object.assign({}, d, { files: next })
    }
    MouseArea { anchors.fill: parent; onClicked: win.sourceDraft = null }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 540); height: Math.min(392, parent.height - 32); radius: 16
        color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }
        Row {
            x: 24; y: 20; spacing: 8
            IconGlyph { iconName: "link"; glyphColor: win.teal; width: 17; height: 17; anchors.verticalCenter: parent.verticalCenter }
            Label { text: "重新关联来源"; font.pixelSize: 18; font.bold: true; color: win.ink }
        }
        Label { x: 24; y: 52; width: parent.width - 48; color: win.teal; font.weight: Font.DemiBold; text: win.peerLabel + " · " + sourceDialog.files.length + " / " + sourceDialog.roots + " 项" }
        Label {
            x: 24; y: 80; width: parent.width - 48; wrapMode: Text.WordWrap; elide: Text.ElideNone; font.pixelSize: 12
            color: sourceDialog.invalid ? win.danger : win.muted
            text: sourceDialog.invalid ? "选择的项目重复或数量超过原任务，请重新添加。" : "按原顺序选择同一卷内移动的原文件或文件夹。副本请另建任务。核对只在本机进行，继续发送时会再次检查授权。"
        }
        Row {
            x: 24; y: 136; spacing: 8
            Action { objectName: "sourceFiles"; width: 100; height: 32; iconName: "fileUp"; iconSize: 13; label: "添加文件"; onClicked: sourceDialog.append("file") }
            Action { objectName: "sourceFolders"; width: 112; height: 32; iconName: "folderUp"; iconSize: 13; label: "添加文件夹"; onClicked: sourceDialog.append("folder") }
            Action { objectName: "sourcePaste"; width: 100; height: 32; iconName: "clipboard"; iconSize: 13; label: "粘贴文件"; onClicked: sourceDialog.append("paste") }
            Action {
                objectName: "sourceClear"; width: 34; height: 32; iconOnly: true; iconName: "trash"; iconSize: 14; danger: true
                label: "清空"; tipText: "清空清单"
                onClicked: {
                    sourceDialog.invalid = false
                    if (win.sourceOpen) win.sourceDraft = Object.assign({}, win.sourceDraft, { files: [] })
                }
            }
        }
        Rectangle {
            x: 24; y: 180; width: parent.width - 48; height: parent.height - 246; radius: 10
            color: win.cInput; border.width: 1; border.color: win.cBorder
            Flickable {
                anchors.fill: parent; anchors.margins: 10; clip: true
                contentWidth: width; contentHeight: sourceLabel.implicitHeight; boundsBehavior: Flickable.StopAtBounds
                Label {
                    id: sourceLabel; width: parent.width; wrapMode: Text.WrapAnywhere; elide: Text.ElideNone; color: win.ink; font.pixelSize: 12
                    text: sourceDialog.files.map((path, i) => (i + 1) + ". " + path).join("\n")
                }
            }
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 18 } spacing: 8
            Action { id: dismissSource; objectName: "dismissSource"; width: 72; height: 32; label: "取消"; onClicked: win.sourceDraft = null }
            Action {
                objectName: "checkSource"; width: 96; height: 32; iconName: "check"; iconSize: 13; label: "核对清单"; filled: true; opacity: enabled ? 1 : 0.45
                enabled: !sourceDialog.invalid && win.sourceOpen && sourceDialog.files.length === sourceDialog.roots
                onClicked: if (enabled && win.sourceOpen) {
                    const d = win.sourceDraft
                    win.sourceDraft = null
                    bridge.relinkFile(d.owner, d.peer, d.job, d.request, d.files)
                }
            }
        }
    }
}
