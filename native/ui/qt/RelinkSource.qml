import QtQuick

Rectangle {
    readonly property var win: rootController
    function resetFocus() {
        dismissSource.forceActiveFocus()
    }
    id: sourceDialog; color: "#52132E43"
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
        if (!invalid) win.sourceDraft = Object.assign({}, d, {files: next})
    }
    MouseArea { anchors.fill: parent; onClicked: win.sourceDraft = null }
    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width-48,544); height: Math.min(396,parent.height-32); radius: 20; color: "#F8FDFF"
        MouseArea { anchors.fill: parent }
        Label { x:26; y:21; text: "重新关联来源"; font.pixelSize:22; font.bold:true }
        Label { x:26; y:61; width:parent.width-52; color:win.teal; text: win.peerLabel + "   ·   " + sourceDialog.files.length + " / " + sourceDialog.roots + " 项" }
        Label { x:26; y:94; width:parent.width-52; wrapMode: Text.WordWrap; elide: Text.ElideNone; color:win.muted
            text: sourceDialog.invalid ? "选择的项目重复或数量超过原任务，请重新添加。" : "按原顺序选择同一卷内移动的原文件或文件夹。副本请另建任务。核对只在本机进行，继续发送时会再次检查授权。" }
        Row { x:26; y:150; spacing:8
            Action { objectName:"sourceFiles"; label:"添加文件"; onClicked: sourceDialog.append("file") }
            Action { objectName:"sourceFolders"; label:"添加文件夹"; width:110; onClicked: sourceDialog.append("folder") }
            Action { objectName:"sourcePaste"; label:"粘贴文件"; onClicked: sourceDialog.append("paste") }
            Action { objectName:"sourceClear"; label:"清空"; width:82; onClicked: {
                sourceDialog.invalid = false
                if (win.sourceOpen) win.sourceDraft = Object.assign({}, win.sourceDraft, {files:[]})
            } }
        }
        Flickable { x:26; y:204; width:parent.width-52; height:parent.height-284; clip:true
            contentWidth:width; contentHeight:sourceLabel.implicitHeight; boundsBehavior:Flickable.StopAtBounds
            Label { id:sourceLabel; width:parent.width; wrapMode:Text.WrapAnywhere; elide:Text.ElideNone
                text: sourceDialog.files.map((path,i)=>(i+1)+".  "+path).join("\n") }
        }
        Row { anchors { right: parent.right; bottom: parent.bottom; rightMargin:26; bottomMargin:22 } spacing:10
            Action { id:dismissSource; objectName:"dismissSource"; label:"取消"; onClicked:win.sourceDraft=null }
            Action { objectName:"checkSource"; label:"核对清单"; filled:true; opacity: enabled ? 1 : 0.45
                enabled: !sourceDialog.invalid && win.sourceOpen && sourceDialog.files.length === sourceDialog.roots
                onClicked: if (enabled && win.sourceOpen) {
                    const d = win.sourceDraft
                    win.sourceDraft = null
                    bridge.relinkFile(d.owner,d.peer,d.job,d.request,d.files)
                }
            }
        }
    }
}
