import QtQuick

Rectangle {
    id: dash
    readonly property var win: rootController
    readonly property var snapshot: win.snapshot
    property bool copied: false
    enabled: !win.settingsOpen && !win.passwordTarget && !win.reviewing && !win.remarkId && !win.metricsOpen && !win.historyOpen && !win.sourceOpen && !win.hostTransferOpen
    color: win.cCanvas

    Timer { id: copiedTimer; interval: 1500; onTriggered: dash.copied = false }

    // Always-on medium-density falling particles behind opaque matte cards
    ParticleField {
        anchors.fill: parent
        darkTheme: win.darkTheme
        z: 0
    }

    // 56px Left Icon Rail (100% opaque matte)
    Rectangle {
        id: rail
        x: 0; y: 0; width: 56; height: parent.height
        color: win.cRail
        z: 2
        Rectangle { anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 1; color: win.cBorder }

        // Top navigation group
        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 16
            spacing: 8
            Item {
                width: 38; height: 38
                Rectangle {
                    x: -9; y: 9; width: 3; height: 20; radius: 2
                    color: win.teal
                }
                Action {
                    anchors.fill: parent
                    iconOnly: true; iconName: "grid"; iconSize: 19
                    activeTint: true; label: "工作台"; tipText: "工作台"
                }
            }
            Action {
                objectName: "fileHistory"
                visible: win.historyAllowed
                width: 38; height: 38
                iconOnly: true; iconName: "history"; iconSize: 19
                label: "传输记录"; tipText: "传输记录"
                onClicked: if (win.historyAllowed) { win.historyOwner = win.localId; bridge.showHistory(win.localId, true) }
            }
        }

        // Bottom utility group
        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 14
            spacing: 8
            Rectangle { width: 24; height: 1; color: win.cBorder; anchors.horizontalCenter: parent.horizontalCenter }
            Action {
                objectName: "toggleTheme"
                width: 38; height: 38
                iconOnly: true; iconName: win.darkTheme ? "sun" : "moon"; iconSize: 18
                label: win.darkTheme ? "切换浅色主题" : "切换深色主题"
                tipText: win.darkTheme ? "切至浅色" : "切至深色"
                onClicked: win.toggleTheme()
            }
            Action {
                objectName: "openSettings"
                visible: !!win.localId && snapshot.status === "online"
                width: 38; height: 38
                iconOnly: true; iconName: "settings"; iconSize: 18
                label: "设置"; tipText: "设置"
                onClicked: win.openSettings(0)
            }
            Action {
                objectName: "logout"
                visible: !!snapshot.interactive && (snapshot.status === "online" || !!snapshot.canStop)
                width: 38; height: 38
                iconOnly: true; iconName: "logout"; iconSize: 18; danger: true
                label: "注销"; tipText: "注销登录"
                onClicked: bridge.logout()
            }
        }
    }

    // Transparent main content pane (particles show cleanly in margins & gaps)
    Item {
        x: 56; y: 0; width: parent.width - 56; height: parent.height
        z: 1

        // Compact top bar
        Item {
            x: 24; y: 12; width: parent.width - 48; height: 38
            Row {
                anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; spacing: 10
                Rectangle {
                    radius: 8; width: 28; height: 28; color: win.teal
                    Label { anchors.centerIn: parent; text: "AD"; font.bold: true; font.pixelSize: 12; color: win.cOnAccent }
                }
                Label { height: 28; text: "AnkiDesk"; font.pixelSize: 16; font.bold: true; color: win.ink }
            }
            Row {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Rectangle {
                    height: 26; radius: 13; width: statusRow.implicitWidth + 18
                    anchors.verticalCenter: parent.verticalCenter
                    color: win.hosting ? win.cDangerTint : (snapshot.status === "online" ? win.cAccentTint : win.cSurface)
                    border.width: 1
                    border.color: win.hosting ? win.cDangerBorder : (snapshot.status === "online" ? win.cAccentBorder : win.cBorder)
                    Row {
                        id: statusRow; anchors.centerIn: parent; spacing: 6
                        Rectangle {
                            width: 6; height: 6; radius: 3; anchors.verticalCenter: parent.verticalCenter
                            color: win.hosting ? win.danger : (snapshot.status === "online" ? win.cSuccess : win.muted)
                        }
                        Label {
                            font.pixelSize: 11; font.weight: Font.DemiBold
                            color: win.hosting ? win.danger : (snapshot.status === "online" ? win.teal : win.muted)
                            text: win.hosting ? (win.desktop.control === false ? "只读共享" : "正在被控") : (snapshot.status === "online" ? "在线" : snapshot.status === "error" ? "连接失败" : "重连中…")
                        }
                    }
                }
                Action {
                    objectName: "stopHostTop"; visible: win.hosting; danger: true; filled: true; height: 30; width: 96
                    iconName: "stop"; iconSize: 14; label: "停止共享"
                    onClicked: bridge.viewAction("end-view", win.desktop.sid, win.desktop.peer)
                }
            }
        }

        // Hero Dual-Card Row (100% opaque matte cards)
        Row {
            id: heroRow
            x: 24; y: 60; width: parent.width - 48; height: 132; spacing: 14

            // Left Card: Local 9-digit Connect Code
            Rectangle {
                width: Math.floor((heroRow.width - 14) * 0.48); height: heroRow.height
                radius: 14; color: win.cSurface; border.width: 1; border.color: win.cBorder
                Row {
                    x: 18; y: 12; height: 22; spacing: 6
                    IconGlyph { iconName: Qt.platform.os === "windows" ? "windows" : "macos"; glyphColor: win.muted; width: 15; height: 15; anchors.verticalCenter: parent.verticalCenter }
                    Label { text: "本机连接码"; font.pixelSize: 12; font.weight: Font.DemiBold; color: win.muted; height: 22 }
                }
                // Compact matte toggle switch (retains allowCodeToggle contract)
                Action {
                    objectName: "allowCodeToggle"
                    anchors.right: parent.right; anchors.rightMargin: 16; y: 12
                    width: 40; height: 22; radius: 11; iconOnly: true
                    filled: snapshot.allowCodeConnect !== false
                    border.width: 1
                    border.color: snapshot.allowCodeConnect !== false ? win.teal : win.cBorderStrong
                    color: snapshot.allowCodeConnect !== false ? win.teal : win.cSwitchOff
                    label: snapshot.allowCodeConnect !== false ? "允许连接码被控：开" : "允许连接码被控：关"
                    tipText: label
                    Rectangle {
                        width: 16; height: 16; radius: 8
                        y: 3
                        x: snapshot.allowCodeConnect !== false ? parent.width - 19 : 3
                        color: "#FFFFFF"
                    }
                    onClicked: if (win.localId) bridge.setAllowCodeConnect(win.localId, snapshot.allowCodeConnect === false)
                }
                Label {
                    objectName: "localConnectCode"
                    x: 18; y: 40; width: parent.width - 36; height: 38
                    text: snapshot.connectCode ? win.formatCode(snapshot.connectCode) : "— — —"
                    font.pixelSize: 27; font.bold: true; color: win.ink; font.family: Qt.platform.os === "osx" ? "Menlo" : "Consolas"
                }
                Row {
                    x: 18; y: 86; spacing: 6
                    Action {
                        objectName: "copyCode"; height: 30; width: 32; iconOnly: true
                        iconName: dash.copied ? "check" : "copy"; iconSize: 15
                        activeTint: dash.copied
                        label: dash.copied ? "已复制" : "复制连接码"; tipText: label
                        onClicked: if (snapshot.connectCode) { bridge.copyText(snapshot.connectCode); dash.copied = true; copiedTimer.restart() }
                    }
                    Action {
                        objectName: "rotateCode"; height: 30; width: 32; iconOnly: true
                        iconName: "refresh"; iconSize: 15
                        label: "刷新连接码"; tipText: label
                        onClicked: if (win.localId) bridge.rotateConnectCode(win.localId)
                    }
                }
                Rectangle {
                    anchors.right: parent.right; anchors.rightMargin: 16; y: 88
                    height: 26; width: lockRow.implicitWidth + 16; radius: 6
                    color: (snapshot.access && snapshot.access.required) ? win.cAccentTint : win.cInput
                    border.width: 1
                    border.color: (snapshot.access && snapshot.access.required) ? win.cAccentBorder : win.cBorder
                    Row {
                        id: lockRow; anchors.centerIn: parent; spacing: 4
                        IconGlyph {
                            iconName: (snapshot.access && snapshot.access.required) ? "lock" : "unlock"
                            glyphColor: (snapshot.access && snapshot.access.required) ? win.teal : win.muted
                            width: 12; height: 12; anchors.verticalCenter: parent.verticalCenter
                        }
                        Label {
                            font.pixelSize: 11; font.weight: Font.Medium
                            color: (snapshot.access && snapshot.access.required) ? win.teal : win.muted
                            text: (snapshot.access && snapshot.access.required) ? "已加密" : "免密"
                        }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.openSettings(0) }
                }
            }

            // Right Card: Connect Remote Device by 9-digit code (NO 信令就绪 badge)
            Rectangle {
                width: heroRow.width - 14 - Math.floor((heroRow.width - 14) * 0.48); height: heroRow.height
                radius: 14; color: win.cSurface; border.width: 1; border.color: win.cBorder
                Row {
                    x: 18; y: 12; height: 22; spacing: 6
                    IconGlyph { iconName: "plug"; glyphColor: win.muted; width: 15; height: 15; anchors.verticalCenter: parent.verticalCenter }
                    Label { text: "连接远程设备"; font.pixelSize: 12; font.weight: Font.DemiBold; color: win.muted; height: 22 }
                }
                Rectangle {
                    x: 18; y: 40; width: parent.width - 36; height: 38; radius: 8; color: win.cInput
                    border.width: codeInput.activeFocus ? 2 : 1
                    border.color: codeInput.activeFocus ? win.teal : win.cBorder
                    Label {
                        x: 12; height: parent.height; text: "输入对方 9 位连接码"; color: win.cMuted2
                        visible: codeInput.text.length === 0; font.pixelSize: 13
                    }
                    TextInput {
                        id: codeInput; objectName: "connectCodeInput"
                        anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                        verticalAlignment: TextInput.AlignVCenter
                        font.pixelSize: 16; font.bold: true; color: win.ink; clip: true
                        font.family: Qt.platform.os === "osx" ? "Menlo" : "Consolas"
                        maximumLength: 15; selectByMouse: true
                        Accessible.name: "输入对方 9 位连接码"
                        text: win.codeDraft
                        onTextChanged: win.codeDraft = text
                        Keys.onReturnPressed: if (codeInput.text.replace(/[^0-9]/g, "").length === 9 && win.localId && !win.hosting)
                            bridge.connectByCode(win.localId, codeInput.text, "", false)
                    }
                }
                Row {
                    x: 18; y: 86; width: parent.width - 36; spacing: 8
                    Action {
                        objectName: "connectByCode"; height: 30; width: 88; filled: true
                        iconName: "connect"; iconSize: 14; label: "连接"
                        enabled: win.codeDraft.replace(/[^0-9]/g, "").length === 9 && !!win.localId && !win.hosting && snapshot.status === "online"
                        opacity: enabled ? 1 : 0.45
                        onClicked: if (enabled) bridge.connectByCode(win.localId, win.codeDraft, "", false)
                    }
                    Action {
                        objectName: "sendByCode"; height: 30; width: 32; iconOnly: true
                        iconName: "fileUp"; iconSize: 15; label: "发文件"; tipText: "通过连接码发送文件"
                        enabled: win.codeDraft.replace(/[^0-9]/g, "").length === 9 && !!win.localId && !!snapshot.canTransfer && snapshot.status === "online"
                        opacity: enabled ? 1 : 0.45
                        onClicked: if (enabled) bridge.sendFileByCode(win.localId, win.codeDraft, win.nextFileRate, false)
                    }
                    Label {
                        objectName: "connectError"
                        visible: win.desktopError
                        height: 30; font.pixelSize: 11; color: win.danger
                        width: Math.max(40, parent.width - 136)
                        text: win.desktopText()
                    }
                }
            }
        }

        // Active session mini-banner
        Loader {
            id: sessionLoader
            active: win.inSession
            x: 24; y: 204; width: parent.width - 48; height: 48
            sourceComponent: Rectangle {
                objectName: "sessionPanel"
                radius: 12
                color: win.desktop.host ? win.cDangerTint : win.cAccentTint
                border.width: 1
                border.color: win.desktop.host ? win.cDangerBorder : win.cAccentBorder
                Label {
                    objectName: "sessionStatus"
                    x: 14; y: win.hasMetrics ? 5 : 0; height: win.hasMetrics ? 20 : 48
                    width: Math.max(60, parent.width - 180)
                    font.weight: Font.DemiBold; font.pixelSize: 12; color: win.ink
                    text: win.desktopText() + " · " + win.desktopPeer
                }
                Label {
                    objectName: "streamStats"; visible: win.hasMetrics
                    x: 14; y: 25; height: 18; width: Math.max(60, parent.width - 180)
                    font.pixelSize: 11; color: win.desktop.host ? win.danger : win.teal; text: win.describeVideo()
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.metricsSession = win.desktop.sid }
                }
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                    Action {
                        objectName: "toggleSessionClip"
                        visible: win.desktop.phase === "active" && !win.desktop.host
                        width: 32; height: 30; iconOnly: true; iconName: "clipboard"; iconSize: 15
                        activeTint: win.sessionClipAuto
                        label: win.sessionClipAuto ? "双向剪贴板：开" : "双向剪贴板：关"
                        tipText: label
                        onClicked: bridge.toggleSessionClipboard(win.desktop.sid, win.desktop.peer, !win.sessionClipAuto)
                    }
                    Action {
                        objectName: "endView"; width: 92; height: 30; danger: true; filled: true
                        iconName: "stop"; iconSize: 13
                        label: win.desktop.host ? "停止共享" : "结束连接"
                        onClicked: bridge.viewAction("end-view", win.desktop.sid, win.desktop.peer)
                    }
                }
            }
        }

        // Device List Header (transparent wrapper so particles drift cleanly)
        Item {
            x: 24; y: sessionLoader.active ? 264 : 206; width: parent.width - 48; height: 34
            Row {
                anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Label { text: "我的设备"; font.pixelSize: 14; font.bold: true; color: win.ink; height: 24 }
                Rectangle {
                    height: 20; radius: 5; width: countLbl.implicitWidth + 12
                    color: win.cSurface; border.width: 1; border.color: win.cBorder
                    anchors.verticalCenter: parent.verticalCenter
                    Label { id: countLbl; anchors.centerIn: parent; text: String(win.devices.length); color: win.muted; font.pixelSize: 11; font.bold: true }
                }
            }
            Row {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                Rectangle {
                    color: win.cInput; radius: 8; height: 30; width: 200
                    border.width: query.activeFocus ? 2 : 1
                    border.color: query.activeFocus ? win.teal : win.cBorder
                    IconGlyph { x: 9; anchors.verticalCenter: parent.verticalCenter; iconName: "search"; glyphColor: win.muted; width: 13; height: 13 }
                    Label { x: 28; height: parent.height; text: "搜索名称、备注或编号"; color: win.cMuted2; visible: query.text.length === 0; font.pixelSize: 12 }
                    TextInput {
                        id: query; objectName: "query"
                        anchors.fill: parent; anchors.leftMargin: 28; anchors.rightMargin: 10
                        verticalAlignment: TextInput.AlignVCenter; font.pixelSize: 12; color: win.ink; clip: true
                        onTextChanged: win.searchText = text; maximumLength: 128
                        Keys.onEscapePressed: clear()
                    }
                }
                Action {
                    objectName: "filterOnline"; height: 30; width: 32; iconOnly: true
                    iconName: "filter"; iconSize: 15; activeTint: win.onlineOnly
                    label: win.onlineOnly ? "仅在线：开" : "仅在线"; tipText: label
                    onClicked: win.onlineOnly = !win.onlineOnly
                }
                Action {
                    objectName: "refresh"; height: 30; width: 32; iconOnly: true
                    iconName: "refresh"; iconSize: 15; label: "刷新列表"; tipText: "刷新列表"
                    onClicked: bridge.refresh()
                }
            }
        }

        // Device List (100% opaque matte cards)
        ListView {
            id: list; objectName: "deviceList"
            anchors {
                fill: parent
                topMargin: sessionLoader.active ? 308 : 250
                leftMargin: 24; rightMargin: 24
                bottomMargin: transferLoader.active ? 98 : 34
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
                width: list.width; height: 64; radius: 12
                color: cardMouse.containsMouse ? win.cHover : win.cSurface
                border.width: 1
                border.color: cardMouse.containsMouse ? win.cBorderStrong : win.cBorder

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
                    Rectangle { anchors.fill: parent; radius: 12; visible: parent.containsDrag; color: win.cAccentTint; opacity: 0.72; border.color: win.teal; border.width: 2 }
                }

                // Vector platform icon avatar + online presence dot
                Rectangle {
                    x: 14; y: 13; width: 38; height: 38; radius: 10
                    color: card.modelData.online ? win.cAccentTint : win.cInput
                    border.width: 1
                    border.color: card.modelData.online ? win.cAccentBorder : win.cBorder
                    IconGlyph {
                        anchors.centerIn: parent; width: 18; height: 18
                        iconName: card.modelData.platform
                        glyphColor: card.modelData.online ? win.teal : win.muted
                    }
                    Rectangle {
                        width: 9; height: 9; radius: 5
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        anchors.rightMargin: -2; anchors.bottomMargin: -2
                        color: card.modelData.online ? win.cSuccess : win.cMuted2
                        border.width: 2; border.color: card.color
                    }
                }
                MouseArea {
                    id: cardMouse
                    objectName: "details-" + (card.modelData.id || "")
                    anchors { left: parent.left; top: parent.top; bottom: parent.bottom; right: cardActions.left }
                    visible: !!snapshot.interactive && !!card.modelData.id
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: win.detailId = card.modelData.id
                }
                Row {
                    x: 64; y: 10; height: 24; width: cardActions.x - 72; spacing: 5
                    Label {
                        id: deviceTitle; objectName: "deviceName-" + (card.modelData.id || "")
                        height: parent.height; font.weight: Font.DemiBold; font.pixelSize: 13; color: win.ink
                        width: Math.min(implicitWidth, Math.max(0, parent.width - suffix.width - edit.width - 2 * parent.spacing))
                        text: win.remarks[card.modelData.id] || card.modelData.name
                    }
                    Label {
                        id: suffix; objectName: "deviceSuffix-" + (card.modelData.id || "")
                        height: parent.height; color: win.cMuted2; font.pixelSize: 11
                        font.family: Qt.platform.os === "osx" ? "Menlo" : "Consolas"
                        text: win.deviceSuffix(card.modelData)
                    }
                    Rectangle {
                        id: edit; objectName: "editRemark-" + (card.modelData.id || "")
                        visible: !!win.remarkOwner && !!card.modelData.id
                        width: visible ? 24 : 0; height: 24; radius: 6; activeFocusOnTab: true
                        color: pointer.containsMouse || activeFocus ? win.cAccentTint : "transparent"
                        border.width: activeFocus ? 1 : 0
                        border.color: win.teal
                        function openEditor() { win.remarkId = card.modelData.id }
                        Accessible.role: Accessible.Button
                        Accessible.name: "编辑设备备注：" + deviceTitle.text + " " + suffix.text
                        Accessible.onPressAction: openEditor()
                        Keys.onReturnPressed: openEditor(); Keys.onSpacePressed: openEditor()
                        IconGlyph {
                            anchors.centerIn: parent; width: 13; height: 13
                            iconName: "pencil"
                            glyphColor: pointer.containsMouse ? win.teal : win.muted
                        }
                        MouseArea {
                            id: pointer; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onEntered: win.hoverTip = "编辑备注"
                            onExited: if (win.hoverTip === "编辑备注") win.hoverTip = ""
                            onClicked: edit.openEditor()
                        }
                    }
                }
                Row {
                    x: 64; y: 35; height: 18; spacing: 6
                    Label {
                        height: 18; font.pixelSize: 11; color: win.muted
                        text: card.modelData.platform
                    }
                    Rectangle {
                        visible: !!card.modelData.local
                        height: 16; radius: 4; width: localBadge.implicitWidth + 10
                        color: win.cAccentTint; border.width: 1; border.color: win.cAccentBorder
                        anchors.verticalCenter: parent.verticalCenter
                        Label { id: localBadge; anchors.centerIn: parent; text: "本机"; font.pixelSize: 10; font.weight: Font.DemiBold; color: win.teal }
                    }
                    IconGlyph {
                        visible: win.savedPeers.includes(card.modelData.id) && !card.modelData.local
                        iconName: "lock"; glyphColor: win.muted; width: 12; height: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Row {
                    id: cardActions
                    anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                    spacing: 6
                    Action {
                        objectName: "sendFolder"
                        visible: card.canSend && Qt.platform.os === "windows"
                        height: 30; width: 32; iconOnly: true; iconName: "folderUp"; iconSize: 15
                        label: "发文件夹"; tipText: "发送文件夹"
                        onClicked: bridge.sendFile(win.localId, card.modelData.id, win.nextFileRate, true)
                    }
                    Action {
                        objectName: "sendFile"
                        visible: card.canSend
                        height: 30; width: 32; iconOnly: true; iconName: "fileUp"; iconSize: 15
                        label: "发文件"; tipText: "发送文件"
                        onClicked: bridge.sendFile(win.localId, card.modelData.id, win.nextFileRate, false)
                    }
                    Action {
                        objectName: "fileTask"
                        visible: !!snapshot.canTransfer && card.busy
                        height: 30; width: 32; iconOnly: true; iconName: "transfer"; iconSize: 15
                        label: "查看任务"; tipText: "查看传输任务"
                        onClicked: bridge.selectFile(card.modelData.id)
                    }
                    Action {
                        objectName: "viewDevice"
                        visible: !!snapshot.canView && !card.modelData.local && !!card.modelData.online && !win.hosting
                        height: 30; width: 70; filled: true; iconName: "connect"; iconSize: 13
                        label: card.existingView ? "返回" : "连接"
                        onClicked: bridge.connectDevice(win.localId, card.modelData.id, "", false)
                    }
                }
            }
        }

        // Docked matte transfer bar
        Loader {
            id: transferLoader
            active: !!win.snapshot.canTransfer && !!win.task.phase
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 24; rightMargin: 24; bottomMargin: 32 }
            height: 58
            sourceComponent: Rectangle {
                objectName: "transferPanel"
                radius: 12; color: win.cSurface; border.width: 1; border.color: win.cBorderStrong
                Action {
                    id: cycleFiles; objectName: "cycleFiles"; visible: win.jobs.length > 1
                    x: 10; y: 12; width: 48; height: 28
                    label: (win.jobs.findIndex(j => j.peer === win.task.peer) + 1) + "/" + win.jobs.length
                    onClicked: win.nextJob()
                }
                Label {
                    objectName: "transferStatus"
                    x: cycleFiles.visible ? 66 : 14; y: 8; height: 19
                    width: Math.max(60, transferButtons.x - x - 8)
                    font.weight: Font.DemiBold; font.pixelSize: 12; color: win.ink
                    text: win.progressText() + " · " + win.peerLabel
                }
                Label {
                    objectName: "transferDetail"
                    x: cycleFiles.visible ? 66 : 14; y: 27; height: 17
                    width: Math.max(60, transferButtons.x - x - 8)
                    font.pixelSize: 11; color: win.muted
                    text: win.progressDetail()
                }
                Rectangle {
                    x: 14; y: 49; height: 3; radius: 2; width: parent.width - 28; color: win.cBorder
                    Rectangle {
                        height: 3; radius: 2; color: win.task.phase === "paused" ? win.cWarning : win.teal
                        width: parent.width * (win.task.phase === "complete" ? 1 : win.task.total ? Math.min(1, (win.task.bytes || 0) / win.task.total) : 0)
                    }
                }
                Row {
                    id: transferButtons
                    anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter; verticalCenterOffset: -3 }
                    spacing: 5
                    Action {
                        objectName: "openLocation"
                        visible: !win.task.sender && (win.task.phase === "complete" || !!win.task.directory)
                        height: 28; width: 30; iconOnly: true; iconName: "folderOpen"; iconSize: 14
                        activeTint: win.task.phase === "complete"; label: "打开位置"; tipText: "打开接收目录"
                        onClicked: bridge.openDirectory(win.task.directory || snapshot.defaultDownloadDir || "")
                    }
                    Action {
                        objectName: "pauseFile"; visible: win.task.phase === "sending" && !!win.task.resumable
                        height: 28; width: 30; iconOnly: true; iconName: "pause"; iconSize: 13
                        label: "暂停"; tipText: "暂停传输"
                        onClicked: bridge.pauseFile(win.task.sid)
                    }
                    Action {
                        objectName: "relinkSource"; visible: win.canRelink
                        height: 28; width: 30; iconOnly: true; iconName: "link"; iconSize: 14
                        label: "重新关联"; tipText: "重新关联来源"
                        onClicked: if (win.canRelink) win.sourceDraft = { owner: win.localId, peer: win.task.peer, job: win.task.job, request: win.task.sourceNonce, roots: win.task.roots, files: [] }
                    }
                    Action {
                        objectName: "resumeFile"; visible: !snapshot.canStop && win.task.phase === "paused"
                        enabled: win.resumeOnline && !win.task.needsSource && win.task.sourceCheck !== "checking"
                        opacity: enabled ? 1 : 0.45; height: 28; width: 30; iconOnly: true; iconName: "play"; iconSize: 13; filled: true
                        label: "继续"; tipText: "继续传输"
                        onClicked: if (enabled) bridge.resumeFile(win.task.job, false)
                    }
                    Action {
                        objectName: "discardFile"; visible: !snapshot.canStop && win.task.phase === "paused"
                        height: 28; width: 30; iconOnly: true; iconName: "close"; iconSize: 13; danger: true
                        label: "取消"; tipText: "取消任务"
                        onClicked: bridge.resumeFile(win.task.job, true)
                    }
                    Action {
                        objectName: "cancelFile"; visible: win.transferActive && win.task.phase !== "paused"
                        height: 28; width: 30; iconOnly: true; iconName: "close"; iconSize: 13; danger: true
                        label: "取消"; tipText: "取消任务"
                        onClicked: bridge.cancelFile(win.task.sid)
                    }
                }
            }
        }

        // Subtle footer notice
        Label {
            objectName: "clientNotice"
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 24; rightMargin: 24; bottomMargin: 8 }
            height: 20; font.pixelSize: 11; color: win.cMuted2
            text: win.selectionError ? "请选择有效的本地文件或文件夹（最多 64 项）" :
                  snapshot.deviceNotice === "revoked" ? "已撤销设备" :
                  snapshot.deviceNotice === "unknown" ? "撤销结果未知，请刷新列表" :
                  snapshot.connectCodeNotice === "failed" ? "连接码更新失败，请重试" :
                  snapshot.resources && snapshot.resources.denied === "count" ? "已达并发上限，请在设置中调整" :
                  snapshot.resources && snapshot.resources.denied === "memory" ? "远控内存预算不足，请在设置中调整" :
                  "支持将文件直接拖到设备卡片或远控窗口发送"
        }
    }
}
