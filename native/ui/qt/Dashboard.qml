import QtQuick

Rectangle {
    id: dash
    readonly property var win: rootController
    readonly property var snapshot: win.snapshot
    property bool copied: false
    enabled: !win.settingsOpen && !win.passwordTarget && !win.reviewing && !win.remarkId && !win.metricsOpen && !win.historyOpen && !win.sourceOpen && !win.hostTransferOpen
    gradient: Gradient {
        GradientStop { position: 0; color: "#DFF2F6" }
        GradientStop { position: 1; color: "#F2F4FA" }
    }

    Timer { id: copiedTimer; interval: 1500; onTriggered: dash.copied = false }

    // Top bar
    Item {
        x: 28; y: 20; width: parent.width - 56; height: 42
        Row {
            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; spacing: 10
            Rectangle {
                radius: 11; width: 38; height: 38; color: win.teal
                Label { anchors.centerIn: parent; text: "AD"; font.bold: true; font.pixelSize: 16; color: "white" }
            }
            Label { height: 38; text: "AnkiDesk"; font.pixelSize: 21; font.bold: true }
        }
        Row {
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 10
            Rectangle {
                height: 30; radius: 15; width: statusTxt.implicitWidth + 24
                anchors.verticalCenter: parent.verticalCenter
                color: win.hosting ? "#FCE8E6" : (snapshot.status === "online" ? "#E0F3F0" : "#EDF1F5")
                Label {
                    id: statusTxt; anchors.centerIn: parent; font.pixelSize: 12; font.weight: Font.DemiBold
                    color: win.hosting ? win.danger : (snapshot.status === "online" ? win.teal : win.muted)
                    text: win.hosting ? (win.desktop.control === false ? "只读共享" : "正在被控") : (snapshot.status === "online" ? "在线" : snapshot.status === "error" ? "连接失败" : "重连中…")
                }
            }
            Action {
                objectName: "stopHostTop"; visible: win.hosting; danger: true; filled: true; height: 34; width: 92
                label: "立即停止"
                onClicked: bridge.viewAction("end-view", win.desktop.sid, win.desktop.peer)
            }
            Action {
                objectName: "openSettings"; visible: !!win.localId && snapshot.status === "online"
                height: 34; width: 72; label: "设置"
                onClicked: win.openSettings(0)
            }
            Action {
                objectName: "logout"; visible: !!snapshot.interactive && (snapshot.status === "online" || !!snapshot.canStop)
                height: 34; width: 72; label: "注销"
                onClicked: bridge.logout()
            }
        }
    }

    // Hero Dual-Card Row
    Row {
        id: heroRow
        x: 28; y: 74; width: parent.width - 56; height: 138; spacing: 14

        // Left Card: Local 9-digit Connect Code
        Rectangle {
            width: Math.floor((heroRow.width - 14) * 0.48); height: heroRow.height
            radius: 18; color: "#E6FFFFFF"; border.color: "#FFFFFF"
            Label { x: 20; y: 14; text: "本机连接码"; font.pixelSize: 13; font.weight: Font.DemiBold; color: win.muted }
            Action {
                objectName: "allowCodeToggle"
                anchors.right: parent.right; anchors.rightMargin: 16; y: 10
                width: 112; height: 28; filled: snapshot.allowCodeConnect !== false
                label: snapshot.allowCodeConnect !== false ? "允许被控: 开" : "允许被控: 关"
                onClicked: if (win.localId) bridge.setAllowCodeConnect(win.localId, snapshot.allowCodeConnect === false)
            }
            Label {
                objectName: "localConnectCode"
                x: 20; y: 42; width: parent.width - 40; height: 42
                text: snapshot.connectCode ? win.formatCode(snapshot.connectCode) : "— — —"
                font.pixelSize: 30; font.bold: true; color: win.ink
            }
            Row {
                x: 20; y: 92; spacing: 8
                Action {
                    objectName: "copyCode"; height: 32; width: 74; filled: dash.copied
                    label: dash.copied ? "已复制" : "复制"
                    onClicked: if (snapshot.connectCode) { bridge.copyText(snapshot.connectCode); dash.copied = true; copiedTimer.restart() }
                }
                Action {
                    objectName: "rotateCode"; height: 32; width: 66
                    label: "刷新"
                    onClicked: if (win.localId) bridge.rotateConnectCode(win.localId)
                }
                Label {
                    height: 32; font.pixelSize: 12
                    color: (snapshot.access && snapshot.access.required) ? win.teal : win.muted
                    text: (snapshot.access && snapshot.access.required) ? "已启用连接密码" : "免密直连"
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.openSettings(0) }
                }
            }
        }

        // Right Card: Connect Remote Device by 9-digit code
        Rectangle {
            width: heroRow.width - 14 - Math.floor((heroRow.width - 14) * 0.48); height: heroRow.height
            radius: 18; color: "#E6FFFFFF"; border.color: "#FFFFFF"
            Label { x: 20; y: 14; text: "连接远程设备"; font.pixelSize: 13; font.weight: Font.DemiBold; color: win.muted }
            Rectangle {
                x: 20; y: 44; width: parent.width - 40; height: 40; radius: 10; color: "#F7FBFC"
                border.width: codeInput.activeFocus ? 2 : 1
                border.color: codeInput.activeFocus ? win.teal : "#CFE0E8"
                Label {
                    x: 14; height: parent.height; text: "输入对方 9 位连接码"; color: "#8BA1B0"
                    visible: codeInput.text.length === 0; font.pixelSize: 15
                }
                TextInput {
                    id: codeInput; objectName: "connectCodeInput"
                    anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
                    verticalAlignment: TextInput.AlignVCenter
                    font.pixelSize: 18; font.bold: true; color: win.ink; clip: true
                    maximumLength: 15; selectByMouse: true
                    Accessible.name: "输入对方 9 位连接码"
                    text: win.codeDraft
                    onTextChanged: win.codeDraft = text
                    Keys.onReturnPressed: if (codeInput.text.replace(/[^0-9]/g, "").length === 9 && win.localId && !win.hosting)
                        bridge.connectByCode(win.localId, codeInput.text, "", false)
                }
            }
            Row {
                x: 20; y: 92; spacing: 8
                Action {
                    objectName: "connectByCode"; height: 32; width: 88; filled: true
                    enabled: win.codeDraft.replace(/[^0-9]/g, "").length === 9 && !!win.localId && !win.hosting && snapshot.status === "online"
                    opacity: enabled ? 1 : 0.45
                    label: "连接"
                    onClicked: if (enabled) bridge.connectByCode(win.localId, win.codeDraft, "", false)
                }
                Action {
                    objectName: "sendByCode"; height: 32; width: 82
                    enabled: win.codeDraft.replace(/[^0-9]/g, "").length === 9 && !!win.localId && !!snapshot.canTransfer && snapshot.status === "online"
                    opacity: enabled ? 1 : 0.45
                    label: "发文件"
                    onClicked: if (enabled) bridge.sendFileByCode(win.localId, win.codeDraft, win.nextFileRate, false)
                }
                Label {
                    objectName: "connectError"
                    visible: win.desktopError
                    height: 32; font.pixelSize: 12; color: win.danger
                    width: Math.max(40, heroRow.width * 0.5 - 220)
                    text: win.desktopText()
                }
            }
        }
    }

    // Active session bar
    Loader {
        id: sessionLoader
        active: win.inSession
        x: 28; y: 224; width: parent.width - 56; height: 48
        sourceComponent: Rectangle {
            objectName: "sessionPanel"
            radius: 14; color: "#D9F4EE"; border.color: "#A9DDD3"
            Label {
                objectName: "sessionStatus"
                x: 16; y: win.hasMetrics ? 4 : 0; height: win.hasMetrics ? 22 : 48
                width: Math.max(60, parent.width - 280)
                font.weight: Font.DemiBold; font.pixelSize: 13
                text: win.desktopText() + " · " + win.desktopPeer
            }
            Label {
                objectName: "streamStats"; visible: win.hasMetrics
                x: 16; y: 24; height: 20; width: Math.max(60, parent.width - 280)
                font.pixelSize: 11; color: win.teal; text: win.describeVideo()
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.metricsSession = win.desktop.sid }
            }
            Row {
                anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Action {
                    objectName: "toggleSessionClip"
                    visible: win.desktop.phase === "active" && !win.desktop.host
                    width: 106; height: 30; filled: win.sessionClipAuto
                    label: win.sessionClipAuto ? "剪贴板: 开" : "剪贴板: 停"
                    onClicked: bridge.toggleSessionClipboard(win.desktop.sid, win.desktop.peer, !win.sessionClipAuto)
                }
                Action {
                    objectName: "endView"; width: 88; height: 30; danger: true; filled: true
                    label: win.desktop.host ? "停止共享" : "结束连接"
                    onClicked: bridge.viewAction("end-view", win.desktop.sid, win.desktop.peer)
                }
            }
        }
    }

    // Device List Header
    Item {
        x: 28; y: sessionLoader.active ? 284 : 226; width: parent.width - 56; height: 36
        Row {
            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; spacing: 10
            Label { text: "我的设备"; font.pixelSize: 18; font.bold: true }
            Label { text: win.devices.length + " 台"; color: win.muted; font.pixelSize: 13 }
        }
        Row {
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Rectangle {
                color: "#DAFFFFFF"; radius: 9; height: 32; width: 200
                border.color: query.activeFocus ? win.teal : "#D0DFE7"
                Label { x: 12; height: parent.height; text: "搜索名称、备注或编号"; color: win.muted; visible: query.text.length === 0; font.pixelSize: 13 }
                TextInput {
                    id: query; objectName: "query"; anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter; font.pixelSize: 13; color: win.ink; clip: true
                    onTextChanged: win.searchText = text; maximumLength: 128
                    Keys.onEscapePressed: clear()
                }
            }
            Action { objectName: "filterOnline"; height: 32; width: 78; label: "仅在线"; filled: win.onlineOnly; onClicked: win.onlineOnly = !win.onlineOnly }
            Action { objectName: "refresh"; height: 32; width: 64; label: "刷新"; filled: true; onClicked: bridge.refresh() }
        }
    }

    // Device List
    ListView {
        id: list; objectName: "deviceList"
        anchors {
            fill: parent
            topMargin: sessionLoader.active ? 328 : 270
            leftMargin: 28; rightMargin: 28
            bottomMargin: transferLoader.active ? 104 : 42
        }
        spacing: 8; clip: true; model: win.devices; boundsBehavior: Flickable.StopAtBounds
        Label {
            anchors.centerIn: parent
            visible: list.count === 0; color: win.muted
            text: snapshot.status === "online" ? "没有符合条件的设备" : "设备列表暂不可用"
        }
        delegate: Rectangle {
            id: card
            required property var modelData
            readonly property bool busy: win.jobs.some(j => j.peer === card.modelData.id)
            readonly property bool canSend: !!snapshot.canTransfer && !!win.localId && !card.modelData.local && !!card.modelData.online && !busy && win.jobs.length < 5
            readonly property bool existingView: win.sessions.some(s => s.peer === card.modelData.id)
            width: list.width; height: 68; radius: 14; color: "#DEFFFFFF"; border.color: "#FFFFFF"

            DropArea {
                anchors.fill: parent; enabled: card.canSend
                onEntered: drag => { drag.accepted = drag.hasUrls && !!(drag.supportedActions & Qt.CopyAction) }
                onDropped: drop => {
                    drop.accepted = false
                    if (!drop.hasUrls || !card.canSend || !(drop.supportedActions & Qt.CopyAction)) return
                    const files = bridge.draftDrop(drop.urls)
                    if (!files.length) { win.selectionError = true; return }
                    win.selectionError = false
                    bridge.sendDraft(win.localId, card.modelData.id, win.nextFileRate, files)
                    drop.accept(Qt.CopyAction)
                }
                Rectangle { anchors.fill: parent; radius: 14; visible: parent.containsDrag; color: "#22006E70"; border.color: win.teal; border.width: 2 }
            }

            Rectangle {
                x: 16; y: 15; width: 38; height: 38; radius: 10; color: "#E3F1F2"
                Label {
                    anchors.centerIn: parent; font.pixelSize: 16; font.bold: true; color: win.teal
                    text: card.modelData.platform.slice(0, 1).toUpperCase()
                }
            }
            MouseArea {
                objectName: "details-" + (card.modelData.id || "")
                anchors { left: parent.left; top: parent.top; bottom: parent.bottom; right: cardActions.left }
                visible: !!snapshot.interactive && !!card.modelData.id
                cursorShape: Qt.PointingHandCursor
                onClicked: win.detailId = card.modelData.id
            }
            Row {
                x: 68; y: 9; height: 28; width: cardActions.x - 76; spacing: 4
                Label {
                    id: deviceTitle; objectName: "deviceName-" + (card.modelData.id || "")
                    height: parent.height; font.weight: Font.DemiBold; font.pixelSize: 15
                    width: Math.min(implicitWidth, Math.max(0, parent.width - suffix.width - edit.width - 2 * parent.spacing))
                    text: win.remarks[card.modelData.id] || card.modelData.name
                }
                Rectangle {
                    id: edit; objectName: "editRemark-" + (card.modelData.id || "")
                    visible: !!win.remarkOwner && !!card.modelData.id
                    width: visible ? 28 : 0; height: 28; radius: 7; activeFocusOnTab: true
                    color: pointer.containsMouse || activeFocus ? "#DBF2F3" : "transparent"
                    border.color: activeFocus ? "#3978C9" : "transparent"
                    function openEditor() { win.remarkId = card.modelData.id }
                    Accessible.role: Accessible.Button
                    Accessible.name: "编辑设备备注：" + deviceTitle.text + " " + suffix.text
                    Accessible.onPressAction: openEditor()
                    Keys.onReturnPressed: openEditor(); Keys.onSpacePressed: openEditor()
                    Canvas {
                        anchors.centerIn: parent; width: 16; height: 16; antialiasing: true
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.strokeStyle = "#516C81"; ctx.lineWidth = 1.4; ctx.lineJoin = "round"
                            ctx.beginPath(); ctx.moveTo(2, 14); ctx.lineTo(3, 10); ctx.lineTo(11.5, 1.5)
                            ctx.lineTo(14.5, 4.5); ctx.lineTo(6, 13); ctx.closePath()
                            ctx.moveTo(9.5, 3.5); ctx.lineTo(12.5, 6.5); ctx.stroke()
                        }
                    }
                    MouseArea {
                        id: pointer; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: edit.openEditor()
                    }
                }
                Label {
                    id: suffix; objectName: "deviceSuffix-" + (card.modelData.id || "")
                    height: parent.height; color: "#687887"; font.pixelSize: 12
                    text: win.deviceSuffix(card.modelData)
                }
            }
            Label {
                x: 68; y: 36; height: 18; width: Math.max(80, cardActions.x - 76); font.pixelSize: 12; color: win.muted
                text: card.modelData.platform + (card.modelData.local ? " · 本机" : "") +
                      (win.savedPeers.includes(card.modelData.id) ? " · 已记密码" : "")
            }
            Row {
                id: cardActions
                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                spacing: 8
                Action {
                    objectName: "viewDevice"
                    visible: !!snapshot.canView && !card.modelData.local && !!card.modelData.online && !win.hosting
                    height: 32; width: 66; filled: true
                    label: card.existingView ? "返回" : "连接"
                    onClicked: bridge.connectDevice(win.localId, card.modelData.id, "", false)
                }
                Action {
                    objectName: "sendFolder"
                    visible: card.canSend && Qt.platform.os === "windows"
                    height: 32; width: 76; label: "发文件夹"
                    onClicked: bridge.sendFile(win.localId, card.modelData.id, win.nextFileRate, true)
                }
                Action {
                    objectName: "sendFile"
                    visible: card.canSend
                    height: 32; width: 68; label: "发文件"
                    onClicked: bridge.sendFile(win.localId, card.modelData.id, win.nextFileRate, false)
                }
                Action {
                    objectName: "fileTask"
                    visible: !!snapshot.canTransfer && card.busy
                    height: 32; width: 74; label: "查看任务"
                    onClicked: bridge.selectFile(card.modelData.id)
                }
                Row {
                    width: 48; height: 32; spacing: 5
                    Rectangle { width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter; color: card.modelData.online ? "#008572" : "#99AAB7" }
                    Label { text: card.modelData.online ? "在线" : "离线"; font.pixelSize: 12; color: card.modelData.online ? win.teal : win.muted }
                }
            }
        }
    }

    // Transfer Progress Bar
    Loader {
        id: transferLoader
        active: !!win.snapshot.canTransfer && !!win.task.phase
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 28; rightMargin: 28; bottomMargin: 36 }
        height: 60
        sourceComponent: Rectangle {
            objectName: "transferPanel"
            radius: 13; color: "#F2FFFFFF"; border.color: "#C9DFE5"
            Action {
                id: cycleFiles; objectName: "cycleFiles"; visible: win.jobs.length > 1
                x: 10; y: 12; width: 64; height: 30
                label: (win.jobs.findIndex(j => j.peer === win.task.peer) + 1) + "/" + win.jobs.length
                onClicked: win.nextJob()
            }
            Label {
                objectName: "transferStatus"
                x: cycleFiles.visible ? 84 : 14; y: 8; height: 20
                width: Math.max(60, transferButtons.x - x - 8)
                font.weight: Font.DemiBold; font.pixelSize: 13
                text: win.progressText() + " · " + win.peerLabel
            }
            Label {
                objectName: "transferDetail"
                x: cycleFiles.visible ? 84 : 14; y: 29; height: 18
                width: Math.max(60, transferButtons.x - x - 8)
                font.pixelSize: 12; color: win.muted
                text: win.progressDetail()
            }
            Rectangle {
                x: 14; y: 52; height: 3; radius: 2; width: parent.width - 28; color: "#D7E6EE"
                Rectangle {
                    height: 3; radius: 2; color: win.teal
                    width: parent.width * (win.task.phase === "complete" ? 1 : win.task.total ? Math.min(1, (win.task.bytes || 0) / win.task.total) : 0)
                }
            }
            Row {
                id: transferButtons
                anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter; verticalCenterOffset: -3 }
                spacing: 6
                Action {
                    objectName: "openLocation"
                    visible: !win.task.sender && (win.task.phase === "complete" || !!win.task.directory)
                    height: 30; width: 78; filled: win.task.phase === "complete"; label: "打开位置"
                    onClicked: bridge.openDirectory(win.task.directory || snapshot.defaultDownloadDir || "")
                }
                Action {
                    objectName: "pauseFile"; visible: win.task.phase === "sending" && !!win.task.resumable
                    height: 30; width: 60; label: "暂停"
                    onClicked: bridge.pauseFile(win.task.sid)
                }
                Action {
                    objectName: "relinkSource"; visible: win.canRelink
                    height: 30; width: 76; label: "重新关联"
                    onClicked: if (win.canRelink) win.sourceDraft = { owner: win.localId, peer: win.task.peer, job: win.task.job, request: win.task.sourceNonce, roots: win.task.roots, files: [] }
                }
                Action {
                    objectName: "resumeFile"; visible: !snapshot.canStop && win.task.phase === "paused"
                    enabled: win.resumeOnline && !win.task.needsSource && win.task.sourceCheck !== "checking"
                    opacity: enabled ? 1 : 0.45; height: 30; width: 64; filled: true; label: "继续"
                    onClicked: if (enabled) bridge.resumeFile(win.task.job, false)
                }
                Action {
                    objectName: "discardFile"; visible: !snapshot.canStop && win.task.phase === "paused"
                    height: 30; width: 60; label: "取消"
                    onClicked: bridge.resumeFile(win.task.job, true)
                }
                Action {
                    objectName: "cancelFile"; visible: win.transferActive && win.task.phase !== "paused"
                    height: 30; width: 60; label: "取消"
                    onClicked: bridge.cancelFile(win.task.sid)
                }
            }
        }
    }

    // Bottom footer bar
    Item {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 28; rightMargin: 28; bottomMargin: 6 }
        height: 26
        Label {
            objectName: "clientNotice"
            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 104; font.pixelSize: 12; color: win.muted
            text: win.selectionError ? "请选择有效的本地文件或文件夹（最多 64 项）" :
                  snapshot.deviceNotice === "revoked" ? "已撤销设备" :
                  snapshot.deviceNotice === "unknown" ? "撤销结果未知，请刷新列表" :
                  snapshot.connectCodeNotice === "failed" ? "连接码更新失败，请重试" :
                  snapshot.resources && snapshot.resources.denied === "count" ? "已达并发上限，请在设置中调整" :
                  snapshot.resources && snapshot.resources.denied === "memory" ? "远控内存预算不足，请在设置中调整" :
                  "支持将文件直接拖到设备卡片或远控窗口发送"
        }
        Action {
            objectName: "fileHistory"; visible: win.historyAllowed
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
            width: 82; height: 24; label: "传输记录"
            onClicked: if (win.historyAllowed) { win.historyOwner = win.localId; bridge.showHistory(win.localId, true) }
        }
    }
}
