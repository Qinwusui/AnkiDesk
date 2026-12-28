import QtQuick

Rectangle {
    id: dlg
    readonly property var win: rootController
    readonly property var proxyState: (win.snapshot && win.snapshot.proxy) ? win.snapshot.proxy : ({ mode: "direct", host: "", port: 0, username: "", hasPassword: false, activeMode: "direct", degraded: false, testing: false, testSeq: 0, testResult: ({}) })

    property string draftMode: "direct"
    property bool keepSaved: false
    property bool showPwd: false
    property bool confirmingReconnect: false
    property string localError: ""
    property string testingKey: ""
    property int testingStartSeq: -1
    property string lastTestedKey: ""
    property var lastResult: null
    property bool parsingUri: false
    property string pendingSaveMode: ""

    readonly property bool isManual: draftMode === "http" || draftMode === "socks5"
    readonly property bool hasActiveWork: win.inSession || win.hosting || win.transferActive
    readonly property var hostInput: hostBox.input
    readonly property var portInput: portBox.input
    readonly property var userInput: userBox.input
    readonly property var passInput: passBox.input
    readonly property string draftKey: draftMode + "|" + hostInput.text.trim() + "|" + portInput.text.trim() + "|" + userInput.text + "|" + (passInput.text.length ? ("N:" + passInput.text) : (keepSaved ? "KEEP" : "NONE"))
    readonly property bool testPassedForDraft: !isManual || (lastTestedKey === draftKey && !!lastResult && !!lastResult.controlOk)
    readonly property bool isTesting: !!proxyState.testing || (testingStartSeq >= 0 && proxyState.testSeq <= testingStartSeq)
    readonly property bool savingAllowed: !isTesting && (isManual ? testPassedForDraft : true)

    function resetFocus() {
        draftMode = proxyState.mode || "direct"
        hostInput.text = proxyState.host || ""
        portInput.text = proxyState.port > 0 ? String(proxyState.port) : ""
        userInput.text = proxyState.username || ""
        passInput.text = ""
        keepSaved = !!proxyState.hasPassword
        showPwd = false
        confirmingReconnect = false
        localError = ""
        testingKey = ""
        testingStartSeq = -1
        lastTestedKey = ""
        lastResult = null
        pendingSaveMode = ""
        closeBtn.forceActiveFocus()
    }

    function decodePct(s) {
        try { return decodeURIComponent(s) } catch (e) { return s }
    }

    function maybeSplitUri(raw) {
        if (parsingUri) return
        const s = String(raw || "").trim()
        if (!s) return
        const uriMatch = s.match(/^(https?|socks5h?):\/\/(?:([^\/:@?#]*)(?::([^\/@?#]*))?@)?(\[[^\]]+\]|[^\/:?#]+):([0-9]{1,5})(?:[\/?#].*)?$/i)
        const bareMatch = !uriMatch ? s.match(/^(\[[^\]]+\]|[^\/\s:@?#]+):([0-9]{1,5})$/) : null
        if (!uriMatch && !bareMatch) return
        parsingUri = true
        if (uriMatch) {
            const scheme = uriMatch[1].toLowerCase()
            draftMode = scheme.startsWith("socks") ? "socks5" : "http"
            if (uriMatch[2] !== undefined) userInput.text = decodePct(uriMatch[2])
            if (uriMatch[3] !== undefined && uriMatch[3].length > 0) {
                passInput.text = decodePct(uriMatch[3])
                keepSaved = false
            }
            let h = uriMatch[4]
            if (h.startsWith("[") && h.endsWith("]")) h = h.slice(1, -1)
            hostInput.text = h
            portInput.text = uriMatch[5]
        } else {
            let h = bareMatch[1]
            if (h.startsWith("[") && h.endsWith("]")) h = h.slice(1, -1)
            hostInput.text = h
            portInput.text = bareMatch[2]
        }
        parsingUri = false
        localError = ""
    }

    function validateManual() {
        const h = hostInput.text.trim()
        const p = Number(portInput.text.trim())
        if (!h || h.length > 253 || /[\s\/\\@?#]/.test(h)) {
            localError = "请输入有效的代理主机地址。"
            return false
        }
        if (!Number.isInteger(p) || p <= 0 || p > 65535) {
            localError = "请输入 1–65535 之间的端口号。"
            return false
        }
        localError = ""
        return true
    }

    function runTest() {
        if (isTesting || !isManual) return
        if (!validateManual()) return
        confirmingReconnect = false
        testingKey = draftKey
        testingStartSeq = proxyState.testSeq || 0
        lastResult = null
        if (typeof bridge.proxyTest === "function") {
            bridge.proxyTest(draftMode, hostInput.text.trim(), Number(portInput.text.trim()), userInput.text, passInput.text, keepSaved)
        }
    }

    function doSave() {
        pendingSaveMode = draftMode
        confirmingReconnect = false
        if (typeof bridge.proxySave === "function") {
            if (isManual)
                bridge.proxySave(draftMode, hostInput.text.trim(), Number(portInput.text.trim()), userInput.text, passInput.text, keepSaved)
            else
                bridge.proxySave(draftMode, "", 0, "", "", false)
        }
        passInput.text = ""
        win.proxyDialogOpen = false
    }

    function requestSave() {
        if (!savingAllowed) return
        if (isManual && !validateManual()) return
        if (hasActiveWork) {
            confirmingReconnect = true
            return
        }
        doSave()
    }

    function errorText(code) {
        const map = {
            "proxy-auth-failed": "代理认证失败（用户名或密码错误）",
            "proxy-unreachable": "无法连接到代理服务器",
            "proxy-timeout": "连接代理超时",
            "server-unreachable": "代理已连通，但无法访问 AnkiDesk 服务",
            "relay-timeout": "TURN/TLS 中继连接超时（媒体可能受限）",
            "relay-unreachable": "TURN/TLS 中继不可达（媒体可能受限）",
            "invalid-proxy": "代理参数格式无效"
        }
        return map[code] || code || "连接失败"
    }

    onProxyStateChanged: {
        if (testingStartSeq >= 0 && !proxyState.testing && proxyState.testSeq > testingStartSeq) {
            lastTestedKey = testingKey
            lastResult = proxyState.testResult || null
            testingStartSeq = -1
        }
    }

    color: win.cScrim
    Keys.onEscapePressed: win.proxyDialogOpen = false
    MouseArea { anchors.fill: parent; onClicked: win.proxyDialogOpen = false }

    component FieldBox: Rectangle {
        id: box
        property alias input: inner
        property string hint: ""
        property int tailReserve: 12
        height: 36; radius: 8
        color: win.cInput
        border.width: inner.activeFocus ? 2 : 1
        border.color: inner.activeFocus ? win.teal : win.cBorder
        Label {
            x: 12; anchors.verticalCenter: parent.verticalCenter
            text: box.hint; color: win.cMuted2; font.pixelSize: 12
            visible: !inner.text
        }
        TextInput {
            id: inner
            anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: box.tailReserve
            verticalAlignment: TextInput.AlignVCenter
            color: win.ink; font.pixelSize: 13; clip: true; selectByMouse: true
            activeFocusOnTab: true
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 36, 480)
        height: dlg.confirmingReconnect ? 470 : (dlg.isManual ? 446 : 240)
        radius: 16
        color: win.cSurface
        border.width: 1
        border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }

        Column {
            anchors { fill: parent; leftMargin: 24; rightMargin: 24; topMargin: 20; bottomMargin: 18 }
            spacing: 12

            Row {
                width: parent.width; height: 28
                IconGlyph { width: 18; height: 18; iconName: "globe"; glyphColor: win.teal; anchors.verticalCenter: parent.verticalCenter }
                Item { width: 8; height: 1 }
                Label { text: "代理设置"; font.pixelSize: 17; font.bold: true; color: win.ink; anchors.verticalCenter: parent.verticalCenter }
                Item { width: parent.width - 140; height: 1 }
                Action {
                    width: 28; height: 28; iconOnly: true; iconName: "close"; iconSize: 14
                    label: "关闭"; onClicked: win.proxyDialogOpen = false
                }
            }

            // Mode segmented row
            Row {
                width: parent.width; spacing: 6
                Action {
                    objectName: "proxyModeDirect"; width: 98; height: 32
                    label: "直连"; activeTint: dlg.draftMode === "direct"
                    onClicked: { dlg.draftMode = "direct"; dlg.localError = ""; dlg.confirmingReconnect = false }
                }
                Action {
                    objectName: "proxyModeSystem"; width: 108; height: 32
                    label: "跟随系统"; activeTint: dlg.draftMode === "system"
                    onClicked: { dlg.draftMode = "system"; dlg.localError = ""; dlg.confirmingReconnect = false }
                }
                Action {
                    objectName: "proxyModeHttp"; width: 104; height: 32
                    label: "HTTP 代理"; activeTint: dlg.draftMode === "http"
                    onClicked: { dlg.draftMode = "http"; dlg.localError = ""; dlg.confirmingReconnect = false }
                }
                Action {
                    objectName: "proxyModeSocks5"; width: 104; height: 32
                    label: "SOCKS5"; activeTint: dlg.draftMode === "socks5"
                    onClicked: { dlg.draftMode = "socks5"; dlg.localError = ""; dlg.confirmingReconnect = false }
                }
            }

            Label {
                width: parent.width; wrapMode: Text.WordWrap; elide: Text.ElideNone
                font.pixelSize: 11; color: win.muted
                text: dlg.draftMode === "direct"
                      ? "直接连接 AnkiDesk 服务。切回直连保存后，将立即清除已保存的代理密码。"
                      : dlg.draftMode === "system"
                        ? "自动跟随系统静态代理及 PAC 脚本（未配置时直连）。保存后立即清除已保存的代理密码。"
                        : dlg.draftMode === "socks5"
                          ? "SOCKS5 默认通过代理端远程解析域名（socks5h）。启用后需先测试信令连通。"
                          : "HTTP CONNECT 隧道代理。支持直接粘贴 http://user:pass@proxy.example:8080 自动拆分。"
            }

            // Manual fields
            Column {
                width: parent.width; spacing: 10
                visible: dlg.isManual

                Row {
                    width: parent.width; spacing: 10
                    Column {
                        width: parent.width - 118; spacing: 4
                        Label { text: "代理主机（支持粘贴完整 URI）"; font.pixelSize: 11; color: win.muted }
                        FieldBox {
                            id: hostBox
                            width: parent.width; hint: "127.0.0.1 或 proxy.example.com"
                            input.objectName: "proxyHost"
                            input.onTextChanged: dlg.maybeSplitUri(input.text)
                        }
                    }
                    Column {
                        width: 108; spacing: 4
                        Label { text: "端口"; font.pixelSize: 11; color: win.muted }
                        FieldBox {
                            id: portBox
                            width: parent.width; hint: dlg.draftMode === "socks5" ? "1080" : "7890"
                            input.objectName: "proxyPort"
                            input.inputMethodHints: Qt.ImhDigitsOnly
                        }
                    }
                }

                Row {
                    width: parent.width; spacing: 10
                    Column {
                        width: (parent.width - 10) / 2; spacing: 4
                        Label { text: "用户名（可选）"; font.pixelSize: 11; color: win.muted }
                        FieldBox {
                            id: userBox
                            width: parent.width; hint: "可选"
                            input.objectName: "proxyUser"
                        }
                    }
                    Column {
                        width: (parent.width - 10) / 2; spacing: 4
                        Label { text: "密码（可选）"; font.pixelSize: 11; color: win.muted }
                        Item {
                            width: parent.width; height: 36
                            FieldBox {
                                id: passBox; width: parent.width; tailReserve: 34
                                hint: (dlg.keepSaved && dlg.proxyState.hasPassword) ? "已保存（留空保留）" : "可选"
                                input.objectName: "proxyPassword"
                                input.echoMode: dlg.showPwd ? TextInput.Normal : TextInput.Password
                                input.inputMethodHints: Qt.ImhSensitiveData | Qt.ImhHiddenText | Qt.ImhNoPredictiveText
                                input.onTextChanged: if (input.text.length > 0) dlg.keepSaved = false
                            }
                            Action {
                                anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                width: 26; height: 26; iconOnly: true
                                iconName: dlg.showPwd ? "eyeOff" : "eye"; iconSize: 14
                                label: dlg.showPwd ? "隐藏密码" : "显示密码"
                                onClicked: dlg.showPwd = !dlg.showPwd
                            }
                        }
                    }
                }

                // Dual-layer test result card
                Rectangle {
                    width: parent.width; height: 68; radius: 10
                    color: win.cInput; border.width: 1; border.color: win.cBorder
                    Column {
                        anchors { fill: parent; leftMargin: 12; rightMargin: 12; topMargin: 9; bottomMargin: 9 }
                        spacing: 6
                        Row {
                            width: parent.width; spacing: 8
                            Label { text: "信令服务"; font.pixelSize: 11; color: win.muted; width: 58 }
                            Label {
                                font.pixelSize: 11; font.weight: Font.DemiBold
                                color: dlg.isTesting ? win.muted
                                       : (dlg.lastTestedKey === dlg.draftKey && dlg.lastResult)
                                         ? (dlg.lastResult.controlOk ? win.cSuccess : win.danger)
                                         : win.muted
                                text: dlg.isTesting ? "测试中…"
                                      : (dlg.lastTestedKey === dlg.draftKey && dlg.lastResult)
                                        ? (dlg.lastResult.controlOk
                                           ? ("✓ 通过 · " + dlg.lastResult.controlMs + " ms")
                                           : ("✗ " + dlg.errorText(dlg.lastResult.controlError)))
                                        : "待测试（通过后可保存）"
                            }
                        }
                        Row {
                            width: parent.width; spacing: 8
                            Label { text: "中继隧道"; font.pixelSize: 11; color: win.muted; width: 58 }
                            Label {
                                font.pixelSize: 11; font.weight: Font.DemiBold
                                color: dlg.isTesting ? win.muted
                                       : (dlg.lastTestedKey === dlg.draftKey && dlg.lastResult)
                                         ? (dlg.lastResult.relayOk ? win.cSuccess : win.cWarning)
                                         : win.muted
                                text: dlg.isTesting ? "测试中…"
                                      : (dlg.lastTestedKey === dlg.draftKey && dlg.lastResult)
                                        ? (dlg.lastResult.relayOk
                                           ? ("✓ 通过 · " + dlg.lastResult.relayMs + " ms")
                                           : ("⚠ " + dlg.errorText(dlg.lastResult.relayError)))
                                        : "待测试"
                            }
                        }
                    }
                }
            }

            Label {
                visible: dlg.localError !== ""
                width: parent.width; font.pixelSize: 11; color: win.danger
                text: dlg.localError
            }

            // Reconnect confirmation banner when active session/host/transfer exists
            Rectangle {
                visible: dlg.confirmingReconnect
                width: parent.width; height: 48; radius: 8
                color: win.cWarningTint; border.width: 1; border.color: win.cWarning
                Label {
                    anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
                    font.pixelSize: 11; color: win.cWarning; wrapMode: Text.WordWrap; elide: Text.ElideNone
                    text: "修改代理将断开当前远程会话/文件传输并按新配置重新连接，确认继续？"
                }
            }

            // Footer buttons
            Row {
                width: parent.width; spacing: 8
                Action {
                    objectName: "proxyTestBtn"
                    visible: dlg.isManual
                    width: 108; height: 34
                    enabled: !dlg.isTesting
                    opacity: enabled ? 1 : 0.6
                    iconName: "activity"; iconSize: 14
                    label: dlg.isTesting ? "测试中…" : "测试连接"
                    onClicked: dlg.runTest()
                }
                Item { width: Math.max(8, parent.width - (dlg.isManual ? 108 : 0) - 184); height: 1 }
                Action {
                    id: closeBtn; objectName: "proxyCancelBtn"; width: 76; height: 34
                    label: "取消"; onClicked: win.proxyDialogOpen = false
                }
                Action {
                    objectName: "proxySaveBtn"; width: 92; height: 34; filled: true
                    enabled: dlg.savingAllowed
                    opacity: enabled ? 1 : 0.5
                    label: dlg.confirmingReconnect ? "确认断开并保存" : "保存"
                    onClicked: dlg.confirmingReconnect ? dlg.doSave() : dlg.requestSave()
                }
            }
        }
    }
}
