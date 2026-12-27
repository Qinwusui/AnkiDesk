import QtQuick

Rectangle {
    id: panel
    readonly property var win: rootController
    property int draftMode: 1
    property int draftHeight: 1080
    property int draftFps: 30
    property int draftCodec: 0
    property bool softwareOnly: false
    property bool requirePwd: false
    property bool clearPwd: false
    property bool showPwd: false
    property string pwdText: ""
    property string downloadDraft: ""
    property bool dirInitialized: false
    readonly property string loginStatus: win.snapshot.loginItem || "unavailable"
    readonly property bool loginBlocked: win.hosting || !!win.snapshot.loginItemBlocked
    readonly property bool loginPending: !!win.snapshot.loginItemPending
    function refreshLoginItem() {
        if (win.settingsTab === 2 && win.snapshot.loginItem && !loginPending)
            bridge.requestLoginItem(win.localId, "refresh")
    }
    Connections {
        target: panel.win
        function onActiveChanged() { if (panel.win.active) panel.refreshLoginItem() }
        function onSettingsTabChanged() { panel.refreshLoginItem() }
    }

    function resetFocus() {
        const v = win.snapshot.video || ({})
        draftMode = v.mode !== undefined ? v.mode : 1
        draftHeight = v.height || 1080
        draftFps = v.fps || 30
        draftCodec = v.codec || 0
        softwareOnly = !!v.softwareOnly
        memoryLimit.input.text = String(win.snapshot.resources ? win.snapshot.resources.mib : 1024)
        viewLimit.input.text = String(win.snapshot.resources ? win.snapshot.resources.limit : 0)
        const lim = win.snapshot.fileLimits || ({})
        uploadLimit.input.text = String(Math.round((lim.upload || 0) / 1024))
        downloadLimit.input.text = String(Math.round((lim.download || 0) / 1024))
        requirePwd = !!(win.snapshot.access && win.snapshot.access.required)
        clearPwd = false
        pwdText = ""
        downloadDraft = win.snapshot.defaultDownloadDir || ""
        dirInitialized = true
        closeBtn.forceActiveFocus()
        refreshLoginItem()
    }
    readonly property bool hasConfiguredPwd: !!(win.snapshot.access && win.snapshot.access.configured)
    readonly property bool pwdValid: pwdText.length > 0 ? pwdText.length >= 6 : !requirePwd || hasConfiguredPwd
    color: "#52132E43"
    Keys.onEscapePressed: win.settingsOpen = false
    MouseArea { anchors.fill: parent; onClicked: win.settingsOpen = false }

    Rectangle {
        anchors.centerIn: parent; width: Math.min(parent.width - 48, 600); height: 472; radius: 22; color: "#F8FDFF"
        MouseArea { anchors.fill: parent }
        Label { x: 26; y: 20; text: "设置"; font.pixelSize: 22; font.bold: true }

        // Horizontal tab pills
        Row {
            x: 26; y: 60; spacing: 8
            Action { objectName: "tabSecurity"; width: 112; height: 34; label: "安全与访问"; filled: win.settingsTab === 0; onClicked: win.settingsTab = 0 }
            Action { objectName: "tabVideo"; width: 112; height: 34; label: "画面与性能"; filled: win.settingsTab === 1; onClicked: win.settingsTab = 1 }
            Action { objectName: "tabFiles"; width: 112; height: 34; label: "文件与系统"; filled: win.settingsTab === 2; onClicked: win.settingsTab = 2 }
        }

        // TAB 0: Security & Access
        Item {
            x: 26; y: 110; width: parent.width - 52; height: 294
            visible: win.settingsTab === 0
            enabled: !saveAccessBtn.busy
            Action {
                objectName: "requirePasswordToggle"; x: 0; y: 4; width: 228; height: 36; filled: panel.requirePwd
                label: panel.requirePwd ? "需要密码才能连接 · 已开启" : "需要密码才能连接 · 已关闭"
                onClicked: { panel.clearPwd = false; panel.requirePwd = !panel.requirePwd }
            }
            Action {
                objectName: "clearHostPassword"; anchors.right: parent.right; y: 4; width: 120; height: 36
                visible: panel.hasConfiguredPwd && !panel.requirePwd && !panel.pwdText.length
                label: panel.clearPwd ? "取消清除" : "清除本机密码"
                onClicked: panel.clearPwd = !panel.clearPwd
            }
            Label {
                x: 0; y: 48; width: parent.width; font.pixelSize: 12; color: win.muted
                text: "开启后，同账号与连接码接入均需验证此密码（至少 6 位，端到端校验）。"
            }
            Rectangle {
                x: 0; y: 78; width: parent.width - 84; height: 38; radius: 10; color: "white"
                border.color: pwdInput.activeFocus ? win.teal : "#D0DFE7"
                Label {
                    x: 12; height: parent.height; color: win.muted; font.pixelSize: 13
                    visible: pwdInput.text.length === 0
                    text: panel.clearPwd ? "保存后将清除本机密码" : panel.hasConfiguredPwd ? "输入新密码（留空则保留现有密码）" : "设置连接密码（至少 6 位）"
                }
                TextInput {
                    id: pwdInput; objectName: "hostPasswordInput"
                    anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter; font.pixelSize: 14; color: win.ink; clip: true
                    echoMode: panel.showPwd ? TextInput.Normal : TextInput.Password
                    maximumLength: 512; text: panel.pwdText
                    onTextChanged: { panel.pwdText = text; if (text.length) panel.clearPwd = false }
                }
            }
            Action {
                anchors.right: parent.right; y: 78; width: 74; height: 38
                label: panel.showPwd ? "隐藏" : "显示"
                onClicked: panel.showPwd = !panel.showPwd
            }
            Label {
                x: 0; y: 124; font.pixelSize: 12
                color: panel.pwdValid ? win.muted : win.danger
                text: !panel.pwdValid ? "请输入至少 6 位密码。" : ""
            }
            Label { x: 0; y: 158; font.pixelSize: 13; font.weight: Font.DemiBold; text: "已记住的远端密码" }
            ListView {
                objectName: "savedPasswordList"
                x: 0; y: 184; width: parent.width; height: 96; clip: true; spacing: 6
                model: win.savedPeers
                Label { anchors.centerIn: parent; visible: win.savedPeers.length === 0; color: win.muted; font.pixelSize: 12; text: "暂无已记住的密码" }
                delegate: Rectangle {
                    required property string modelData
                    width: parent.width; height: 38; radius: 8; color: "#EDF5F8"
                    Label { x: 12; anchors.verticalCenter: parent.verticalCenter; text: win.deviceName(modelData); font.pixelSize: 13 }
                    Action {
                        anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                        width: 64; height: 26; label: "清除"
                        onClicked: bridge.forgetSavedPassword(win.localId, modelData)
                    }
                }
            }
            Label {
                objectName: "accessSaveError"
                x: 0; y: 280; width: parent.width - 210; height: 24; color: win.danger; font.pixelSize: 12
                text: saveAccessBtn.errorText
            }
        }

        // TAB 1: Video & Performance + Auto Clipboard
        Item {
            x: 26; y: 110; width: parent.width - 52; height: 294
            visible: win.settingsTab === 1
            Row {
                x: 0; y: 4; spacing: 8
                Action { objectName: "modeSmart"; width: 124; height: 34; label: win.modeNames[1]; filled: panel.draftMode === 1; onClicked: panel.draftMode = 1 }
                Action { objectName: "modeDetail"; width: 124; height: 34; label: win.modeNames[2]; filled: panel.draftMode === 2; onClicked: panel.draftMode = 2 }
                Action { objectName: "modeSmooth"; width: 124; height: 34; label: win.modeNames[3]; filled: panel.draftMode === 3; onClicked: panel.draftMode = 3 }
                Action { objectName: "modeCustom"; width: 124; height: 34; label: win.modeNames[0]; filled: panel.draftMode === 0; onClicked: panel.draftMode = 0 }
            }
            Row {
                x: 0; y: 48; spacing: 8; visible: panel.draftMode === 0
                Repeater { model: [720, 1080, 1440, 2160]
                    Action { required property int modelData; objectName: "height" + modelData; width: 124; height: 32
                        label: modelData === 2160 ? "4K" : modelData + "p"; filled: panel.draftHeight === modelData; onClicked: panel.draftHeight = modelData }
                }
            }
            Row {
                x: 0; y: 88; spacing: 8; visible: panel.draftMode === 0
                Repeater { model: [15, 24, 30, 60]
                    Action { required property int modelData; objectName: "rate" + modelData; width: 124; height: 32
                        label: modelData + " FPS"; filled: panel.draftFps === modelData; onClicked: panel.draftFps = modelData }
                }
            }
            Row {
                x: 0; y: panel.draftMode === 0 ? 132 : 54; spacing: 12
                LimitField { id: memoryLimit; title: "远控预算 (MiB)"; minValue: 250; maxValue: 65536; width: 254; input.objectName: "memoryLimit" }
                LimitField { id: viewLimit; title: "并发上限 (0=仅预算)"; minValue: 0; maxValue: 99999; width: 254; input.objectName: "viewLimit" }
            }
            Row {
                x: 0; y: panel.draftMode === 0 ? 182 : 108; spacing: 8; visible: win.codecSettings
                Repeater { model: win.codecNames
                    Action { required property int index; required property string modelData
                        objectName: "codec" + index; width: 76; height: 30; label: modelData
                        filled: panel.draftCodec === index
                        enabled: !panel.softwareOnly || ![1, 2].includes(index); opacity: enabled ? 1 : 0.42
                        onClicked: if (enabled) panel.draftCodec = index }
                }
                Action {
                    objectName: "softwareOnly"; width: 126; height: 30; filled: panel.softwareOnly
                    label: panel.softwareOnly ? "仅软解: 开" : "仅软解: 关"
                    onClicked: { panel.softwareOnly = !panel.softwareOnly; if (panel.softwareOnly && [1, 2].includes(panel.draftCodec)) panel.draftCodec = 0 }
                }
            }
            Action {
                objectName: "autoClipboardToggle"; x: 0; y: 230; width: 236; height: 36
                filled: win.snapshot.autoClipboard !== false
                label: win.snapshot.autoClipboard !== false ? "双向自动同步剪贴板 · 已开启" : "双向自动同步剪贴板 · 已关闭"
                onClicked: bridge.setAutoClipboard(win.localId, win.snapshot.autoClipboard === false)
            }
            Label {
                objectName: "videoSaveError"
                x: 0; y: 274; width: parent.width - 210; height: 24; color: win.danger; font.pixelSize: 12
                text: saveVideoBtn.errorText
            }
        }

        // TAB 2: Files & System
        Item {
            x: 26; y: 110; width: parent.width - 52; height: 294
            visible: win.settingsTab === 2
            Label { x: 0; y: 4; font.pixelSize: 13; font.weight: Font.DemiBold; text: "默认接收目录" }
            Rectangle {
                x: 0; y: 30; width: parent.width; height: 38; radius: 10; color: "white"; border.color: "#D0DFE7"
                Label {
                    objectName: "downloadDirLabel"
                    x: 12; width: parent.width - 24; height: parent.height; font.pixelSize: 13; color: win.ink
                    text: panel.downloadDraft || win.snapshot.defaultDownloadDir || "Downloads/AnkiDesk"
                }
            }
            Row {
                x: 0; y: 76; spacing: 8
                Action {
                    objectName: "chooseDownloadDir"; height: 32; width: 98; label: "更改目录"
                    onClicked: {
                        const d = bridge.chooseDownloadDir()
                        if (d) { panel.downloadDraft = d; saveDirBtn.track(bridge.saveDownloadDir(win.localId, d)) }
                    }
                }
                Action {
                    objectName: "openDownloadDir"; height: 32; width: 98; label: "打开目录"
                    onClicked: bridge.openDirectory(panel.downloadDraft || win.snapshot.defaultDownloadDir || "")
                }
                Action {
                    objectName: "resetDownloadDir"; height: 32; width: 98; label: "恢复默认"
                    onClicked: { panel.downloadDraft = ""; saveDirBtn.track(bridge.saveDownloadDir(win.localId, "")) }
                }
                SaveAction {
                    id: saveDirBtn; objectName: "saveDownloadDir"; visible: false
                    owner: win.localId; receipt: win.snapshot.downloadDirSave || null; valid: true
                }
            }
            Label { x: 0; y: 124; font.pixelSize: 13; font.weight: Font.DemiBold; text: "传输限速（KiB/s，0 为不限速）" }
            Row {
                x: 0; y: 152; spacing: 12
                LimitField { id: uploadLimit; title: "总上传限速"; minValue: 20; maxValue: 1048576; allowZero: true; width: 254; input.objectName: "uploadLimit" }
                LimitField { id: downloadLimit; title: "总下载限速"; minValue: 20; maxValue: 1048576; allowZero: true; width: 254; input.objectName: "downloadLimit" }
            }
            Label {
                x: 0; y: 204; width: parent.width; font.pixelSize: 12; color: win.muted
                text: "收到文件时自动保存到默认目录，同名自动重命名且保留至少 2 GiB 可用空间。"
                wrapMode: Text.WordWrap; elide: Text.ElideNone
            }
            Action {
                objectName: "loginItemToggle"; x: 0; y: 230; width: 158; height: 32
                filled: panel.loginStatus === "on"
                label: panel.loginPending ? "请确认…" : panel.loginStatus === "approval" ? "开机自启 · 去批准" :
                       panel.loginStatus === "on" ? "开机自启 · 已开启" : panel.loginStatus === "off" ? "开机自启 · 已关闭" : "开机自启 · 不可用"
                enabled: !panel.loginBlocked && !panel.loginPending && ["on", "off", "approval"].includes(panel.loginStatus)
                opacity: enabled ? 1 : 0.6
                onClicked: if (enabled) bridge.requestLoginItem(win.localId, panel.loginStatus)
            }
            Label {
                x: 170; y: 230; width: parent.width - 170; height: 32; font.pixelSize: 12; color: win.muted
                wrapMode: Text.WordWrap; elide: Text.ElideNone
                text: panel.loginBlocked ? "被控期间无法更改，请先结束共享。" :
                      panel.loginStatus === "not-installed" ? (Qt.platform.os === "osx" ? "请先移至「应用程序」文件夹。" : "请先使用安装程序安装。") :
                      panel.loginStatus === "conflict" ? "已存在其他启动项，未覆盖。" :
                      panel.loginStatus === "approval" ? "请在系统设置中批准登录项。" :
                      panel.loginStatus === "unavailable" ? "暂时无法读取系统启动设置。" : "登录系统后在后台启动，不自动打开主窗口。"
            }
            Label {
                objectName: "limitsSaveError"
                x: 0; y: 268; width: parent.width - 210; height: 24; color: win.danger; font.pixelSize: 12
                text: saveLimitsBtn.errorText
            }
        }

        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 26; bottomMargin: 20 } spacing: 10
            Action { id: closeBtn; objectName: "closeSettings"; label: "关闭"; onClicked: win.settingsOpen = false }
            SaveAction {
                id: saveAccessBtn; objectName: "saveAccess"; visible: win.settingsTab === 0
                owner: win.localId; receipt: win.accessReceipt; valid: panel.pwdValid
                onClicked: if (enabled) track(bridge.saveAccessPolicy(win.localId, panel.pwdText, panel.requirePwd,
                                                                    !panel.clearPwd && !panel.pwdText.length && panel.hasConfiguredPwd))
                onCommitted: { panel.clearPwd = false; panel.pwdText = "" }
            }
            SaveAction {
                id: saveVideoBtn; objectName: "saveVideo"; visible: win.settingsTab === 1
                owner: win.localId; receipt: win.snapshot.videoSave || null; valid: memoryLimit.valid && viewLimit.valid
                onClicked: if (enabled) {
                    const h = panel.draftMode === 0 ? panel.draftHeight : (panel.draftMode === 3 ? 1080 : 2160)
                    const f = panel.draftMode === 0 ? panel.draftFps : (panel.draftMode === 3 ? 30 : 60)
                    track(bridge.saveVideo(win.localId, h, f, Number(memoryLimit.input.text), Number(viewLimit.input.text), panel.draftMode, win.codecSettings ? panel.draftCodec : 0, win.codecSettings && panel.softwareOnly))
                }
            }
            SaveAction {
                id: saveLimitsBtn; objectName: "saveLimits"; visible: win.settingsTab === 2
                owner: win.localId; receipt: win.snapshot.limitSave || null; valid: uploadLimit.valid && downloadLimit.valid
                onClicked: if (enabled) track(bridge.saveFileLimits(win.localId, Number(uploadLimit.input.text) * 1024, Number(downloadLimit.input.text) * 1024, "", "", "", 0))
            }
        }
    }
}
