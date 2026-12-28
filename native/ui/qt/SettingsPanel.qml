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
    readonly property bool serviceMode: !!win.snapshot.serviceMode
    readonly property string serviceStatus: win.snapshot.serviceStatus || "unavailable"
    readonly property bool servicePending: !!win.snapshot.servicePending
    readonly property string serviceError: win.snapshot.serviceError || ""

    function refreshLoginItem() {
        if (win.settingsTab === 2 && win.snapshot.loginItem && !panel.serviceMode && !loginPending)
            bridge.requestLoginItem(win.localId, "refresh")
        if (win.settingsTab === 2 && Qt.platform.os === "windows" && !win.snapshot.lab && !servicePending)
            bridge.requestServiceAction(win.localId, "refresh")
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

    color: win.cScrim
    Keys.onEscapePressed: win.settingsOpen = false
    MouseArea { anchors.fill: parent; onClicked: win.settingsOpen = false }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 36, 636)
        height: Math.min(parent.height - 24, 468)
        radius: 16
        color: win.cSurface
        border.width: 1
        border.color: win.cBorderStrong
        MouseArea { anchors.fill: parent }

        Label { x: 24; y: 16; text: "设置"; font.pixelSize: 18; font.bold: true; color: win.ink }

        // Icon-prefixed horizontal tabs
        Row {
            x: 24; y: 50; spacing: 6
            Action {
                objectName: "tabSecurity"; width: 112; height: 32; iconName: "shield"; iconSize: 14
                label: "安全与访问"; activeTint: win.settingsTab === 0
                onClicked: win.settingsTab = 0
            }
            Action {
                objectName: "tabVideo"; width: 112; height: 32; iconName: "activity"; iconSize: 14
                label: "画面与性能"; activeTint: win.settingsTab === 1
                onClicked: win.settingsTab = 1
            }
            Action {
                objectName: "tabFiles"; width: 112; height: 32; iconName: "folderOpen"; iconSize: 14
                label: "文件与系统"; activeTint: win.settingsTab === 2
                onClicked: win.settingsTab = 2
            }
            Action {
                objectName: "tabAppearance"; width: 80; height: 32; iconName: "palette"; iconSize: 14
                label: "外观"; activeTint: win.settingsTab === 3
                onClicked: win.settingsTab = 3
            }
            Action {
                objectName: "tabProxy"; width: 108; height: 32; iconName: "globe"; iconSize: 14
                label: "网络代理"; activeTint: win.settingsTab === 4
                onClicked: win.settingsTab = 4
            }
        }

        // TAB 0: Security & Access
        Item {
            x: 24; y: 98; width: parent.width - 48; height: parent.height - 154
            visible: win.settingsTab === 0
            enabled: !saveAccessBtn.busy
            Action {
                objectName: "requirePasswordToggle"; x: 0; y: 4; width: 224; height: 34; filled: panel.requirePwd
                iconName: panel.requirePwd ? "lock" : "unlock"; iconSize: 14
                label: panel.requirePwd ? "需要密码才能连接 · 已开" : "需要密码才能连接 · 已关"
                onClicked: { panel.clearPwd = false; panel.requirePwd = !panel.requirePwd }
            }
            Action {
                objectName: "clearHostPassword"; anchors.right: parent.right; y: 4; width: 118; height: 34
                visible: panel.hasConfiguredPwd && !panel.requirePwd && !panel.pwdText.length
                danger: true
                label: panel.clearPwd ? "取消清除" : "清除本机密码"
                onClicked: panel.clearPwd = !panel.clearPwd
            }
            Label {
                x: 0; y: 46; width: parent.width; font.pixelSize: 11; color: win.muted
                text: "开启后，同账号与连接码接入均需验证此密码（至少 6 位，端到端校验）。"
            }
            Rectangle {
                x: 0; y: 74; width: parent.width - 42; height: 36; radius: 8; color: win.cInput
                border.width: pwdInput.activeFocus ? 2 : 1
                border.color: pwdInput.activeFocus ? win.teal : win.cBorder
                Label {
                    x: 12; height: parent.height; color: win.cMuted2; font.pixelSize: 12
                    visible: pwdInput.text.length === 0
                    text: panel.clearPwd ? "保存后将清除本机密码" : panel.hasConfiguredPwd ? "输入新密码（留空则保留现有密码）" : "设置连接密码（至少 6 位）"
                }
                TextInput {
                    id: pwdInput; objectName: "hostPasswordInput"
                    anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter; font.pixelSize: 13; color: win.ink; clip: true
                    echoMode: panel.showPwd ? TextInput.Normal : TextInput.Password
                    maximumLength: 512; text: panel.pwdText
                    onTextChanged: { panel.pwdText = text; if (text.length) panel.clearPwd = false }
                }
            }
            Action {
                anchors.right: parent.right; y: 74; width: 34; height: 36; iconOnly: true
                iconName: panel.showPwd ? "eyeOff" : "eye"; iconSize: 15
                label: panel.showPwd ? "隐藏密码" : "显示密码"
                onClicked: panel.showPwd = !panel.showPwd
            }
            Label {
                x: 0; y: 116; font.pixelSize: 11
                color: panel.pwdValid ? win.muted : win.danger
                text: !panel.pwdValid ? "请输入至少 6 位密码。" : ""
            }
            Label { x: 0; y: 146; font.pixelSize: 12; font.weight: Font.DemiBold; color: win.ink; text: "已记住的远端密码" }
            ListView {
                objectName: "savedPasswordList"
                x: 0; y: 172; width: parent.width; height: 92; clip: true; spacing: 6
                model: win.savedPeers
                Label { anchors.centerIn: parent; visible: win.savedPeers.length === 0; color: win.muted; font.pixelSize: 12; text: "暂无已记住的密码" }
                delegate: Rectangle {
                    required property string modelData
                    width: parent.width; height: 36; radius: 8; color: win.cInput; border.width: 1; border.color: win.cBorder
                    Label { x: 12; anchors.verticalCenter: parent.verticalCenter; text: win.deviceName(modelData); font.pixelSize: 12; color: win.ink }
                    Action {
                        anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                        width: 28; height: 26; iconOnly: true; iconName: "trash"; iconSize: 14; danger: true
                        label: "清除已记住密码"; tipText: "清除已记住密码"
                        onClicked: bridge.forgetSavedPassword(win.localId, modelData)
                    }
                }
            }
            Label {
                objectName: "accessSaveError"
                x: 0; anchors.bottom: parent.bottom; width: parent.width - 210; height: 22; color: win.danger; font.pixelSize: 11
                text: saveAccessBtn.errorText
            }
        }

        // TAB 1: Video & Performance + Auto Clipboard
        Item {
            x: 24; y: 98; width: parent.width - 48; height: parent.height - 154
            visible: win.settingsTab === 1
            Row {
                x: 0; y: 4; spacing: 8
                Action { objectName: "modeSmart"; width: 120; height: 32; label: win.modeNames[1]; filled: panel.draftMode === 1; onClicked: panel.draftMode = 1 }
                Action { objectName: "modeDetail"; width: 120; height: 32; label: win.modeNames[2]; filled: panel.draftMode === 2; onClicked: panel.draftMode = 2 }
                Action { objectName: "modeSmooth"; width: 120; height: 32; label: win.modeNames[3]; filled: panel.draftMode === 3; onClicked: panel.draftMode = 3 }
                Action { objectName: "modeCustom"; width: 120; height: 32; label: win.modeNames[0]; filled: panel.draftMode === 0; onClicked: panel.draftMode = 0 }
            }
            Row {
                x: 0; y: 44; spacing: 8; visible: panel.draftMode === 0
                Repeater { model: [720, 1080, 1440, 2160]
                    Action { required property int modelData; objectName: "height" + modelData; width: 120; height: 30
                        label: modelData === 2160 ? "4K" : modelData + "p"; activeTint: panel.draftHeight === modelData; onClicked: panel.draftHeight = modelData }
                }
            }
            Row {
                x: 0; y: 80; spacing: 8; visible: panel.draftMode === 0
                Repeater { model: [15, 24, 30, 60]
                    Action { required property int modelData; objectName: "rate" + modelData; width: 120; height: 30
                        label: modelData + " FPS"; activeTint: panel.draftFps === modelData; onClicked: panel.draftFps = modelData }
                }
            }
            Row {
                x: 0; y: panel.draftMode === 0 ? 120 : 50; spacing: 12
                LimitField { id: memoryLimit; title: "远控预算 (MiB)"; minValue: 250; maxValue: 65536; width: 256; input.objectName: "memoryLimit" }
                LimitField { id: viewLimit; title: "并发上限 (0=仅预算)"; minValue: 0; maxValue: 99999; width: 256; input.objectName: "viewLimit" }
            }
            Row {
                x: 0; y: panel.draftMode === 0 ? 168 : 102; spacing: 6; visible: win.codecSettings
                Repeater { model: win.codecNames
                    Action {
                        required property int index; required property string modelData
                        objectName: "codec" + index; width: 72; height: 30; label: modelData
                        activeTint: panel.draftCodec === index
                        enabled: !panel.softwareOnly || ![1, 2].includes(index); opacity: enabled ? 1 : 0.42
                        onClicked: if (enabled) panel.draftCodec = index
                    }
                }
                Action {
                    objectName: "softwareOnly"; width: 118; height: 30; filled: panel.softwareOnly
                    label: panel.softwareOnly ? "仅软解: 开" : "仅软解: 关"
                    onClicked: { panel.softwareOnly = !panel.softwareOnly; if (panel.softwareOnly && [1, 2].includes(panel.draftCodec)) panel.draftCodec = 0 }
                }
            }
            Action {
                objectName: "autoClipboardToggle"; x: 0; y: 214; width: 236; height: 34
                iconName: "clipboard"; iconSize: 14
                filled: win.snapshot.autoClipboard !== false
                label: win.snapshot.autoClipboard !== false ? "双向自动同步剪贴板 · 已开启" : "双向自动同步剪贴板 · 已关闭"
                onClicked: bridge.setAutoClipboard(win.localId, win.snapshot.autoClipboard === false)
            }
            Label {
                objectName: "videoSaveError"
                x: 0; anchors.bottom: parent.bottom; width: parent.width - 210; height: 22; color: win.danger; font.pixelSize: 11
                text: saveVideoBtn.errorText
            }
        }

        // TAB 2: Files & System (Desktop includes launch-at-login; mobile does not)
        Item {
            x: 24; y: 98; width: parent.width - 48; height: parent.height - 154
            visible: win.settingsTab === 2
            Label { x: 0; y: 0; font.pixelSize: 12; font.weight: Font.DemiBold; color: win.ink; text: "默认接收目录" }
            Rectangle {
                x: 0; y: 22; width: parent.width - 116; height: 36; radius: 8; color: win.cInput; border.width: 1; border.color: win.cBorder
                Label {
                    objectName: "downloadDirLabel"
                    x: 12; width: parent.width - 24; height: parent.height; font.pixelSize: 12; color: win.ink
                    text: panel.downloadDraft || win.snapshot.defaultDownloadDir || "Downloads/AnkiDesk"
                }
            }
            Row {
                anchors.right: parent.right; y: 22; spacing: 6
                Action {
                    objectName: "chooseDownloadDir"; height: 36; width: 34; iconOnly: true; iconName: "pencil"; iconSize: 15
                    label: "更改目录"; tipText: "更改目录"
                    onClicked: {
                        const d = bridge.chooseDownloadDir()
                        if (d) { panel.downloadDraft = d; saveDirBtn.track(bridge.saveDownloadDir(win.localId, d)) }
                    }
                }
                Action {
                    objectName: "openDownloadDir"; height: 36; width: 34; iconOnly: true; iconName: "folderOpen"; iconSize: 15
                    label: "打开目录"; tipText: "打开目录"
                    onClicked: bridge.openDirectory(panel.downloadDraft || win.snapshot.defaultDownloadDir || "")
                }
                Action {
                    objectName: "resetDownloadDir"; height: 36; width: 34; iconOnly: true; iconName: "refresh"; iconSize: 15
                    label: "恢复默认"; tipText: "恢复默认"
                    onClicked: { panel.downloadDraft = ""; saveDirBtn.track(bridge.saveDownloadDir(win.localId, "")) }
                }
                SaveAction {
                    id: saveDirBtn; objectName: "saveDownloadDir"; visible: false
                    owner: win.localId; receipt: win.snapshot.downloadDirSave || null; valid: true
                }
            }
            Label { x: 0; y: 68; font.pixelSize: 12; font.weight: Font.DemiBold; color: win.ink; text: "传输限速（KiB/s，0 为不限速）" }
            Row {
                x: 0; y: 90; spacing: 12
                LimitField { id: uploadLimit; title: "总上传限速"; minValue: 20; maxValue: 1048576; allowZero: true; width: 256; input.objectName: "uploadLimit" }
                LimitField { id: downloadLimit; title: "总下载限速"; minValue: 20; maxValue: 1048576; allowZero: true; width: 256; input.objectName: "downloadLimit" }
            }
            Label {
                x: 0; y: 132; width: parent.width; font.pixelSize: 11; color: win.muted
                text: "收到文件时自动保存到默认目录，同名自动重命名且保留至少 2 GiB 可用空间。"
                wrapMode: Text.WordWrap; elide: Text.ElideNone
            }
            Rectangle {
                objectName: "systemSettingsCard"
                x: 0; y: 156; width: parent.width
                height: windowsServiceRow.visible ? 124 : 66
                radius: 12; color: win.cInput; border.width: 1; border.color: win.cBorder

                Item {
                    x: 0; y: 0; width: parent.width
                    height: windowsServiceRow.visible ? 62 : 66
                    Column {
                        x: 16; anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - (loginApprovalBtn.visible ? 168 : 92); spacing: 3
                        Row {
                            spacing: 8
                            Label { text: "开机自启"; font.pixelSize: 13; font.weight: Font.DemiBold; color: win.ink; anchors.verticalCenter: parent.verticalCenter }
                            Rectangle {
                                visible: panel.serviceMode || panel.loginPending || panel.loginStatus === "approval"
                                height: 18; radius: 5; width: loginPill.implicitWidth + 12
                                anchors.verticalCenter: parent.verticalCenter
                                color: panel.serviceMode ? win.cAccentTint : panel.loginPending ? win.cSurface : win.cWarningTint
                                border.width: 1
                                border.color: panel.serviceMode ? win.cAccentBorder : panel.loginPending ? win.cBorder : win.cWarning
                                Label {
                                    id: loginPill; anchors.centerIn: parent; font.pixelSize: 10; font.weight: Font.DemiBold
                                    color: panel.serviceMode ? win.teal : panel.loginPending ? win.muted : win.cWarning
                                    text: panel.serviceMode ? "服务接管" : panel.loginPending ? "更新中…" : "待批准"
                                }
                            }
                        }
                        Label {
                            width: parent.width; font.pixelSize: 11
                            color: panel.loginStatus === "conflict" ? win.cWarning : win.muted
                            elide: Text.ElideRight
                            text: panel.serviceMode ? "已由无人值守系统服务接管开机自启。" :
                                  panel.loginBlocked ? "被控期间无法更改，请先结束共享。" :
                                  panel.loginStatus === "not-installed" ? (Qt.platform.os === "osx" ? "请先将应用移至「应用程序」文件夹。" : "请先使用安装程序安装后再开启。") :
                                  panel.loginStatus === "conflict" ? "启动项存在冲突，未自动覆盖。" :
                                  panel.loginStatus === "approval" ? "请在系统设置 → 登录项中批准 AnkiDesk。" :
                                  panel.loginStatus === "unavailable" ? "暂时无法读取系统启动设置。" : "登录系统后静默启动到后台，不自动打开主窗口。"
                        }
                    }
                    Row {
                        anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 10
                        Action {
                            id: loginApprovalBtn; objectName: "loginItemApproval"
                            visible: panel.loginStatus === "approval" && !panel.serviceMode && !panel.loginBlocked && !panel.loginPending
                            width: 64; height: 26; activeTint: true; label: "去批准"
                            anchors.verticalCenter: parent.verticalCenter
                            onClicked: bridge.requestLoginItem(win.localId, "approval")
                        }
                        Action {
                            objectName: "loginItemToggle"
                            width: 44; height: 24; radius: 12; iconOnly: true
                            anchors.verticalCenter: parent.verticalCenter
                            filled: panel.loginStatus === "on"
                            border.width: activeFocus ? 2 : 1
                            border.color: activeFocus ? win.teal : ((panel.loginStatus === "on" || panel.serviceMode) ? win.teal : win.cBorderStrong)
                            color: (panel.loginStatus === "on" || panel.serviceMode) ? win.teal : win.cSwitchOff
                            enabled: !panel.serviceMode && !panel.loginBlocked && !panel.loginPending && ["on", "off", "approval"].includes(panel.loginStatus)
                            opacity: enabled ? 1 : 0.52
                            label: panel.loginPending ? "正在更新开机自启…" :
                                   panel.loginStatus === "approval" ? "开机自启：去系统设置批准" :
                                   (panel.loginStatus === "on" || panel.serviceMode) ? "开机自启：已开启" :
                                   panel.loginStatus === "off" ? "开机自启：已关闭" : "开机自启：不可用"
                            tipText: label
                            Rectangle {
                                width: 18; height: 18; radius: 9
                                y: 3
                                x: (panel.loginStatus === "on" || panel.serviceMode) ? parent.width - 21 : 3
                                color: "#FFFFFF"
                                Behavior on x { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                            }
                            onClicked: if (enabled) bridge.requestLoginItem(win.localId, panel.loginStatus)
                        }
                    }
                }

                Rectangle { x: 16; y: 62; width: parent.width - 32; height: 1; color: win.cBorder; visible: windowsServiceRow.visible }

                Item {
                    id: windowsServiceRow
                    objectName: "windowsServiceRow"
                    visible: Qt.platform.os === "windows" && !win.snapshot.lab
                    x: 0; y: 63; width: parent.width; height: 61
                    Column {
                        x: 16; anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 156; spacing: 3
                        Label { text: "无人值守系统服务"; font.pixelSize: 13; font.weight: Font.DemiBold; color: win.ink }
                        Label {
                            width: parent.width; font.pixelSize: 11
                            color: panel.serviceError ? win.danger : win.muted
                            elide: Text.ElideRight
                            text: panel.serviceError ? panel.serviceError :
                                  panel.serviceStatus === "running" ? "系统服务运行中（支持开机在线、锁屏、UAC 与 Ctrl+Alt+Del）。" :
                                  panel.serviceStatus === "outdated" ? "系统服务版本与当前程序不一致，建议同步更新。" :
                                  panel.serviceStatus === "stopped" ? "系统服务已安装但未运行，点击可重新启用。" :
                                  "安装为 SYSTEM 服务以支持无屏幕/锁屏/UAC 远程访问（需管理员权限）。"
                        }
                    }
                    Action {
                        objectName: "windowsServiceToggle"
                        anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter
                        width: 116; height: 30
                        filled: panel.serviceStatus === "outdated"
                        danger: panel.serviceStatus === "running"
                        enabled: !win.hosting && !panel.servicePending && panel.serviceStatus !== "unavailable"
                        opacity: enabled ? 1 : 0.6
                        label: panel.servicePending ? "处理中…" :
                               panel.serviceStatus === "running" ? "停用并卸载服务" :
                               panel.serviceStatus === "outdated" ? "同步更新服务" :
                               panel.serviceStatus === "unavailable" ? "系统服务 · 不可用" : "启用系统服务"
                        onClicked: if (enabled) {
                            const act = panel.serviceStatus === "running" ? "uninstall" :
                                        panel.serviceStatus === "outdated" ? "update" : "install"
                            bridge.requestServiceAction(win.localId, act)
                        }
                    }
                }
            }
            Label {
                objectName: "limitsSaveError"
                x: 0; anchors.bottom: parent.bottom; width: parent.width - 210; height: 22; color: win.danger; font.pixelSize: 11
                text: saveLimitsBtn.errorText
            }
        }

        // TAB 3: Appearance (ONLY Dark / Light matte theme — no particle settings)
        Item {
            x: 24; y: 98; width: parent.width - 48; height: parent.height - 154
            visible: win.settingsTab === 3
            Rectangle {
                width: parent.width; height: 76; radius: 12; color: win.cInput; border.width: 1; border.color: win.cBorder
                Column {
                    x: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 3
                    Label { text: "主题外观"; font.pixelSize: 13; font.weight: Font.DemiBold; color: win.ink }
                    Label { text: "极简哑光实色体系，低干扰工具质感。"; font.pixelSize: 11; color: win.muted }
                }
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                    Action {
                        objectName: "themeDark"; width: 82; height: 32; iconName: "moon"; iconSize: 14
                        label: "深色"; activeTint: win.darkTheme
                        onClicked: win.setThemeDark(true)
                    }
                    Action {
                        objectName: "themeLight"; width: 82; height: 32; iconName: "sun"; iconSize: 14
                        label: "浅色"; activeTint: !win.darkTheme
                        onClicked: win.setThemeDark(false)
                    }
                }
            }
        }

        // TAB 4: Network Proxy
        Item {
            id: proxyTab
            x: 24; y: 98; width: parent.width - 48; height: parent.height - 154
            visible: win.settingsTab === 4
            readonly property var px: win.snapshot.proxy || ({ mode: "direct", host: "", port: 0, degraded: false })
            Rectangle {
                width: parent.width; height: 104; radius: 12; color: win.cInput; border.width: 1; border.color: win.cBorder
                Column {
                    x: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 4; width: parent.width - 210
                    Label {
                        text: proxyTab.px.mode === "direct" ? "当前模式：直连"
                              : proxyTab.px.mode === "system" ? "当前模式：跟随系统代理"
                              : ("当前模式：" + (proxyTab.px.mode === "socks5" ? "SOCKS5 " : "HTTP ") + proxyTab.px.host + ":" + proxyTab.px.port)
                        font.pixelSize: 13; font.weight: Font.DemiBold; color: win.ink
                    }
                    Label {
                        text: proxyTab.px.degraded
                              ? "代理不可用，已临时降级为直连。"
                              : proxyTab.px.mode === "direct"
                                ? "所有请求与远程媒体直接连接。"
                                : "HTTP、信令与 WebRTC 媒体/文件均经代理中继。"
                        font.pixelSize: 11; color: proxyTab.px.degraded ? win.cWarning : win.muted
                    }
                }
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                    Action {
                        visible: !!proxyTab.px.degraded
                        width: 82; height: 32; label: "重新测试"
                        onClicked: if (typeof bridge.proxyRetry === "function") bridge.proxyRetry()
                    }
                    Action {
                        objectName: "openProxyDialogFromSettings"; width: 96; height: 32; filled: true
                        label: "配置代理"
                        onClicked: win.proxyDialogOpen = true
                    }
                }
            }
        }

        Row {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 16 } spacing: 8
            Action { id: closeBtn; objectName: "closeSettings"; width: 76; height: 32; label: "关闭"; onClicked: win.settingsOpen = false }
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
