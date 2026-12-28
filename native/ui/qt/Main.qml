import QtQuick
import QtQuick.Window

Window {
    id: win
    width: 960; height: 620; minimumWidth: 720; minimumHeight: 480
    color: win.cCanvas
    title: snapshot.lab ? "AnkiDesk · 隔离测试" : "AnkiDesk"
    readonly property var rootController: win
    property var snapshot: ({ devices: [], status: "offline" })
    property bool darkTheme: (typeof bridge.readTheme === "function" ? bridge.readTheme() : "dark") !== "light"
    property string hoverTip: ""
    function toggleTheme() {
        setThemeDark(!darkTheme)
    }
    function setThemeDark(isDark) {
        darkTheme = isDark
        if (typeof bridge.saveTheme === "function")
            bridge.saveTheme(isDark ? "dark" : "light")
    }

    readonly property bool contentReady: signingIn ? signInLoader.status === Loader.Ready :
        dashboardLoader.status === Loader.Ready

    // Unified Linear/Raycast matte studio tokens (WCAG AA >= 4.5:1 verified)
    readonly property color cCanvas: darkTheme ? "#0D0F12" : "#F3F5F7"
    readonly property color cRail: darkTheme ? "#111317" : "#F8F9FA"
    readonly property color cSurface: darkTheme ? "#16191E" : "#FFFFFF"
    readonly property color cHover: darkTheme ? "#1C2026" : "#F5F7F9"
    readonly property color cInput: darkTheme ? "#101317" : "#F1F4F6"
    readonly property color cBorder: darkTheme ? "#242931" : "#E2E7EB"
    readonly property color cBorderStrong: darkTheme ? "#323944" : "#CDD5DC"
    readonly property color ink: darkTheme ? "#EDF1F2" : "#111619"
    readonly property color muted: darkTheme ? "#939FA6" : "#55626B"
    readonly property color cMuted2: darkTheme ? "#616D75" : "#84929C"
    readonly property color teal: darkTheme ? "#14B8A6" : "#0C746C"
    readonly property color tealHover: darkTheme ? "#2DD4BF" : "#095E58"
    readonly property color cOnAccent: darkTheme ? "#041A18" : "#FFFFFF"
    readonly property color cAccentTint: darkTheme ? "#102827" : "#E7F5F3"
    readonly property color cAccentBorder: darkTheme ? "#1D5A54" : "#A8DCD6"
    readonly property color cSuccess: darkTheme ? "#22C55E" : "#15803D"
    readonly property color cSuccessTint: darkTheme ? "#102418" : "#E9F7EE"
    readonly property color cWarning: darkTheme ? "#F59E0B" : "#B45309"
    readonly property color cWarningTint: darkTheme ? "#281F0E" : "#FEF4E6"
    readonly property color danger: darkTheme ? "#F87171" : "#C81E1E"
    readonly property color cDangerFill: darkTheme ? "#DC2626" : "#C81E1E"
    readonly property color cDangerTint: darkTheme ? "#2B1314" : "#FDECEC"
    readonly property color cDangerBorder: darkTheme ? "#682527" : "#F3BCBC"
    readonly property color cSwitchOff: darkTheme ? "#2B313B" : "#CDD5DC"
    readonly property color cScrim: darkTheme ? "#B806080A" : "#70111619"

    readonly property bool signingIn: !!snapshot.interactive && ["login", "verify", "pending", "denied", "unavailable", "review-upgrade"].includes(snapshot.status)
    readonly property string localId: snapshot.devices.find(d => d.local)?.id || ""
    readonly property var desktop: snapshot.desktop || ({})
    readonly property var sessions: snapshot.desktops || []
    readonly property bool inSession: ["requesting", "negotiating", "selecting", "active"].includes(desktop.phase)
    readonly property bool hosting: sessions.some(s => s.host) || (inSession && !!desktop.host)
    readonly property bool codecSettings: snapshot.devices.some(d => d.local && d.platform === "macos")
    readonly property var codecNames: ["自动", "H.264", "HEVC", "VP8", "AV1"]
    readonly property var modeNames: ["自定义", "智能", "画质优先", "流畅优先"]

    property bool settingsOpen: false
    property bool proxyDialogOpen: false
    property int settingsTab: 0
    property var passwordTarget: null
    property string lastPasswordSid: ""
    property string detailId: ""
    readonly property string remarkOwner: snapshot.status === "online" && localId ? snapshot.remarkScope || "" : ""
    property var remarks: ({})
    property string remarkId: ""
    readonly property var remarkTarget: remarkId ? snapshot.devices.find(d => d.id === remarkId) : null
    property string metricsSession: ""
    property string historyOwner: ""
    property string hostTransferSession: ""
    readonly property bool hostTransferOpen: !!hostTransferSession && !!snapshot.canTransfer && desktop.host === true &&
        desktop.phase === "active" && desktop.sid === hostTransferSession && !!localId

    property var sourceDraft: null
    property string searchText: ""
    property bool onlineOnly: false
    property bool selectionError: false
    property int nextFileRate: 0
    property string codeDraft: ""

    readonly property var savedPeers: snapshot.savedPasswordPeers || []
    readonly property var detail: detailId && snapshot.status === "online" ? snapshot.devices.find(d => d.id === detailId) || ({}) : ({})
    readonly property bool reviewing: !!detail.id && !settingsOpen && !passwordTarget
    readonly property bool confirming: reviewing && !!snapshot.revoke && snapshot.revoke.peer === detail.id
    readonly property bool hasMetrics: !!desktop.metrics && desktop.phase === "active" && !desktop.paused && !desktop.holding
    readonly property bool metricsOpen: !!metricsSession && metricsSession === desktop.sid && hasMetrics
    readonly property bool historyAllowed: !!localId && !!snapshot.canTransfer && snapshot.status === "online" && !settingsOpen && !passwordTarget && !reviewing
    readonly property bool historyOpen: historyAllowed && historyOwner === localId && !!historyOwner
    readonly property bool canRelink: !!localId && snapshot.status === "online" && task.phase === "paused" &&
        !!task.sender && !!task.sourceNonce && task.sourceCheck !== "checking" && !!task.job && !!task.peer && task.roots >= 1 && task.roots <= 64
    readonly property bool sourceOpen: !!sourceDraft && canRelink && !reviewing && !settingsOpen && !passwordTarget &&
        sourceDraft.owner === localId && sourceDraft.peer === task.peer && sourceDraft.job === task.job && sourceDraft.request === task.sourceNonce

    readonly property var accessReceipt: (snapshot.access && snapshot.access.saveRequest)
        ? ({ owner: localId, request: snapshot.access.saveRequest, status: snapshot.access.saveStatus })
        : null
    readonly property var task: snapshot.transfer || ({})
    readonly property var jobs: snapshot.transfers || (transferActive ? [task] : [])
    readonly property bool transferActive: ["connecting", "retry", "authenticating", "authenticated", "offer", "checking-inbox", "confirming", "waiting-path", "awaiting", "sending", "receiving", "verifying", "paused"].includes(task.phase)
    readonly property bool resumeOnline: task.phase === "paused" && snapshot.status === "online" &&
        snapshot.devices.some(d => d.id === task.peer && d.online && !d.local)
    readonly property string peerLabel: {
        let device = snapshot.devices.find(d => d.id === task.peer)
        return remarks[task.peer] || task.peerName || (device ? device.name : (task.peer ? "设备 · " + task.peer.slice(-6) : "远端设备"))
    }
    readonly property string desktopPeer: {
        let entry = snapshot.devices.find(d => d.id === desktop.peer)
        if (remarks[desktop.peer]) return remarks[desktop.peer]
        if (desktop.peerName) return desktop.peerName
        if (entry) return entry.name
        if (desktop.connectCode) return formatCode(desktop.connectCode)
        return "远程设备"
    }
    readonly property var screenStats: hasMetrics && desktop.metrics.screens ? desktop.metrics.screens : []
    readonly property var devices: {
        const term = searchText.trim().toLowerCase()
        if (!term && !onlineOnly) return snapshot.devices
        return snapshot.devices.filter(d => (!onlineOnly || d.online) && (!term ||
            (d.name + " " + (remarks[d.id] || "") + " " + d.platform + " " + (d.id || "") + " " + deviceSuffix(d)).toLowerCase().includes(term)))
    }
    readonly property bool desktopError: ["relay-denied", "relay-expired", "relay-stopped", "busy", "code-disabled", "not-found", "offline", "permission-denied", "declined", "locked", "access-failed", "timeout"].includes(desktop.phase)
    readonly property var clip: desktop.clipboard || ({})
    readonly property bool sessionClipAuto: clip.autoSync !== undefined ? !!clip.autoSync : (desktop.autoClipboard !== undefined ? !!desktop.autoClipboard : true)

    onRemarkOwnerChanged: {
        remarkId = ""
        remarks = remarkOwner ? bridge.readDeviceRemarks(remarkOwner) : ({})
    }
    onMetricsOpenChanged: if (!metricsOpen && metricsSession) metricsSession = ""
    onHistoryOpenChanged: if (!historyOpen && historyOwner) closeHistory()
    onSourceOpenChanged: if (!sourceOpen && sourceDraft) {
        const old = sourceDraft
        Qt.callLater(function() { if (sourceDraft === old) sourceDraft = null })
    }
    onSigningInChanged: if (signingIn) {
        searchText = ""; onlineOnly = false; settingsOpen = false; passwordTarget = null; detailId = ""
    }
    onSnapshotChanged: {
        if (remarkId && !snapshot.devices.some(d => d.id === remarkId)) remarkId = ""
        if (snapshot.status !== "online" || !snapshot.devices.some(d => d.id === detailId)) detailId = ""
        const d = snapshot.desktop || ({})
        if (d.phase !== "active" || !d.host || d.sid !== hostTransferSession) hostTransferSession = ""
        if (d.host && d.phase === "active" && d.sid && snapshot.hostTransfers === d.sid && snapshot.canTransfer) {
            settingsOpen = false; detailId = ""; remarkId = ""; metricsSession = ""; selectionError = false
            if (historyOwner) closeHistory()
            hostTransferSession = d.sid
        }
        if ((d.phase === "password-required" || d.phase === "access-failed") && d.sid && d.sid !== lastPasswordSid && (d.peer || d.connectCode)) {
            lastPasswordSid = d.sid
            passwordTarget = {
                peer: d.peer || "",
                peerName: remarks[d.peer] || d.peerName || (d.peer ? deviceName(d.peer) : ""),
                connectCode: d.connectCode || "",
                cleared: !!d.savedPasswordCleared,
                failed: d.phase === "access-failed"
            }
        }
        if (d.phase === "active" && passwordTarget) {
            passwordTarget = null
        }
    }

    function formatCode(raw) {
        const digits = String(raw || "").replace(/[^0-9]/g, "")
        if (digits.length !== 9) return digits
        return digits.slice(0, 3) + " " + digits.slice(3, 6) + " " + digits.slice(6, 9)
    }
    function deviceSuffix(row) {
        const suffix = row.local ? (snapshot.connectCode || "").slice(-4) : row.codeSuffix
        if (/^[0-9]{4}$/.test(suffix)) return suffix
        return row.id && row.id.length >= 4 ? row.id.slice(-4) : ""
    }
    function deviceName(id) {
        return remarks[id] || snapshot.devices.find(d => d.id === id)?.name || (id ? "设备 · " + id.slice(-6) : "设备")
    }
    function closeDetail() {
        if (snapshot.revoke && snapshot.revoke.peer === detailId)
            bridge.deviceAction("cancel-revoke", detailId, snapshot.revoke.nonce)
        detailId = ""
    }
    function closeHistory() {
        const old = historyOwner
        historyOwner = ""
        if (old) bridge.showHistory(old, false)
    }
    function openSettings(tab) {
        if (!localId || snapshot.status !== "online") return
        closeDetail()
        settingsTab = tab || 0
        settingsOpen = true
    }
    function seenAt(row) {
        if (row.online) return "当前在线"
        if (!row.lastSeen) return "暂无上线记录"
        let stamp = new Date(row.lastSeen)
        return isNaN(stamp.getTime()) ? "暂无上线记录" : "最后在线：" + Qt.formatDateTime(stamp, "yyyy-MM-dd HH:mm")
    }
    function amount(bytes) {
        if (!bytes) return "0 B"
        if (bytes < 1024) return bytes + " B"
        const units = ["KiB", "MiB", "GiB", "TiB"]
        let n = bytes / 1024, i = 0
        while (n >= 1024 && i < units.length - 1) { n /= 1024; ++i }
        return n.toFixed(1) + " " + units[i]
    }
    function desktopText() {
        if (desktop.paused) return "已暂停共享"
        if (desktop.holding) return "连接波动 · 正在恢复"
        if (desktop.codecSwitching) return "正在切换视频格式"
        const labels = {
            "relay-denied": "中继授权被拒绝，请尝试直连",
            "relay-expired": "中继授权已过期，连接已停止",
            "relay-stopped": "中继授权已撤销，连接已停止",
            requesting: "正在发起连接…",
            negotiating: "正在建立安全通道…",
            selecting: desktop.host ? "正在启动屏幕共享…" : "等待对方画面…",
            active: desktop.host ? (desktop.control === false ? "正在共享 · 仅查看" : "正在被控 · 远程控制中") : "远程控制中",
            busy: "对方正在远程会话中，请稍后再试",
            "code-disabled": "对方已关闭连接码接入",
            "not-found": "未找到对应设备或设备已离线",
            offline: "对方当前离线",
            "password-required": "需要输入连接密码",
            "access-failed": "密码错误，请重试",
            locked: "密码尝试过多，请稍后再试",
            "permission-denied": desktop.permissionDeniedKind === "accessibility"
                ? "被控端未开启辅助功能权限"
                : "被控端未开启屏幕录制权限",
            failed: "连接未建立",
            ended: "连接已结束",
            declined: "连接被拒绝",
            interrupted: "连接已中断",
            timeout: "连接超时"
        }
        const text = labels[desktop.phase] || ""
        return desktop.budgetRelay && ["negotiating", "selecting", "active"].includes(desktop.phase)
            ? text + " · 预算中继"
            : desktop.relayPending && desktop.phase === "requesting"
                ? (desktop.relayRetried ? "直连未成功 · 正在申请中继…" : text + " · 申请中继") : text
    }
    function describeScreen(slot) {
        const m = desktop.metrics
        if (!m || !m.screens || !(m.mask & (1 << slot))) return "未订阅"
        if (m.hidden & (1 << slot)) return "已最小化 · 暂停渲染"
        const s = m.screens[slot]
        if (!s) return "正在采样…"
        const bitrate = s.kbps < 1000 ? s.kbps + " kb/s" : (s.kbps/1000).toFixed(2) + " Mb/s"
        const paths = { "software": "软件", "hardware": "硬件", "arm64 software": "ARM64 软件", "arm64 openh264": "ARM64 软件 (OpenH264)", "arm64 hardware": "ARM64 硬件" }
        return s.width + " × " + s.height + "  ·  " + (s.fps10/10).toFixed(1) + " FPS  ·  " + bitrate + "  ·  " + (paths[s.engine] || s.engine)
    }
    function describeVideo() {
        const m = desktop.metrics
        if (!m || desktop.holding || desktop.paused) return ""
        if (m.screens) {
            const tracks = []
            for (let i = 0; i < m.screens.length; ++i) {
                if (!(m.mask & (1 << i))) continue
                const s = m.screens[i]
                tracks.push("屏" + (i+1) + " " + ((m.hidden & (1 << i)) ? "最小化" : s ? s.height + "p " + (s.fps10/10).toFixed(0) + "fps" : "采样"))
            }
            return tracks.join(" / ") + (m.rtt >= 0 ? " · RTT " + m.rtt + "ms" : "")
        }
        const bitrate = m.kbps < 1000 ? m.kbps + " kb/s" : (m.kbps/1000).toFixed(1) + " Mb/s"
        const rtt = m.rtt < 0 ? "" : " · " + m.rtt + "ms"
        return m.height + "p · " + (m.fps10/10).toFixed(0) + "fps · " + bitrate + rtt
    }
    function codecDetails() {
        const m = desktop.metrics
        if (!m) return ""
        const selected = desktop.selectedCodec || 0
        const requested = desktop.requestedCodec || 0
        const parts = []
        if (selected) {
            if (desktop.codecRevision > 0 && desktop.previousCodec)
                parts.push(codecNames[desktop.previousCodec] + " 故障回退至 " + codecNames[selected])
            else if (requested && requested !== selected)
                parts.push(codecNames[requested] + " 不可用，已切至 " + codecNames[selected])
            else parts.push((requested ? "首选 " : "自动 ") + codecNames[selected])
        }
        if (m.efficient === true) parts.push("高能效")
        return parts.join(" · ")
    }
    function qualityDetails() {
        const m = desktop.metrics
        if (!m) return ""
        const parts = [modeNames[desktop.qualityMode || 0]]
        if (m.codecUs) parts.push((desktop.host ? "编码 " : "解码 ") + (m.codecUs/1000).toFixed(1) + "ms")
        if (m.lossPermille) parts.push("丢包 " + (m.lossPermille/10).toFixed(1) + "%")
        if (m.jitterMs) parts.push("抖动 " + m.jitterMs + "ms")
        if (m.availableKbps) parts.push("带宽 " + (m.availableKbps/1000).toFixed(1) + "Mb/s")
        return parts.join(" · ")
    }
    function sourceSummary() {
        const labels = {
            checking: "正在核对本机来源", matched: "已重新关联 · 等待继续",
            different: "清单不符 · 请检查来源", unavailable: "无法读取 · 请检查来源",
            replaced: "来源不是原文件", unsaved: "未保存新路径",
            "cancel-unsaved": "取消未保存 · 请重试", "checkpoint-unsaved": "断点未更新"
        }
        if (labels[task.sourceCheck]) return labels[task.sourceCheck]
        if (task.needsSource) return "已暂停 · 请重新关联来源"
        return resumeOnline ? "已暂停" : "已暂停 · 等待对方上线"
    }
    function progressText() {
        if (task.phase === "paused") return sourceSummary()
        if (task.phase === "failed" && !task.sender && task.failureReason === "insufficient-space")
            return "接收目录空间不足"
        if (task.phase === "busy") return "对方传输槽位忙"
        if (task.phase === "direct-only") return "文件仅支持直连，代理下不可用"
        if (task.phase === "code-disabled") return "对方已关闭连接码接入"
        const labels = {
            connecting: "正在连接…", retry: "切换线路中…", authenticating: "验证对端…",
            authenticated: "已验证", offer: "接收请求", awaiting: "等待接收…",
            sending: "正在发送", receiving: "正在接收", verifying: "校验中…",
            complete: task.sender ? "发送完成" : "接收完成",
            failed: "传输失败", paused: "已暂停", interrupted: "传输中断",
            declined: "已拒绝", cancelled: "已取消", "auth-failed": "验证失败"
        }
        return labels[task.phase] || ""
    }
    function progressDetail() {
        const parts = []
        if (task.name) parts.push(task.name)
        if (task.total !== undefined) {
            parts.push((task.bytes !== undefined ? amount(task.bytes) + " / " : "") + amount(task.total))
        }
        if (task.speed > 0 && ["sending", "receiving"].includes(task.phase))
            parts.push(amount(task.speed) + "/s")
        return parts.join(" · ")
    }
    function nextJob() {
        const i = jobs.findIndex(j => j.peer === task.peer)
        const next = jobs[(i + 1) % jobs.length]
        if (next) bridge.selectFile(next.peer)
    }

    Loader {
        id: signInLoader; anchors.fill: parent; active: win.signingIn; focus: active
        readonly property var rootController: win
        sourceComponent: SignIn { objectName: "signInForm"; snapshot: win.snapshot }
    }
    Loader {
        id: dashboardLoader; objectName: "dashboardLoader"; anchors.fill: parent; z: 0
        active: !win.signingIn && (win.snapshot.status !== "offline" || !!win.snapshot.serial)
        readonly property var rootController: win
        source: "qrc:/Dashboard.qml"
    }
    Loader {
        anchors.fill: parent; z: 10
        active: !!win.remarkTarget && !!win.remarkOwner; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/DeviceRemark.qml"
    }
    Loader {
        id: detailLoader; anchors.fill: parent; z: 10
        active: win.reviewing; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/DeviceDetails.qml"
    }
    Loader {
        id: metricsLoader; anchors.fill: parent; z: 12
        active: win.metricsOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/VideoDetails.qml"
    }
    Loader {
        anchors.fill: parent; z: 18; active: win.hostTransferOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/HostTransfers.qml"
    }
    Loader {
        id: historyLoader; anchors.fill: parent; z: 12
        active: win.historyOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/TransferHistory.qml"
    }
    Loader {
        id: sourceLoader; anchors.fill: parent; z: 12
        active: win.sourceOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/RelinkSource.qml"
    }
    Loader {
        id: settingsLoader; anchors.fill: parent; z: 16
        active: win.settingsOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/SettingsPanel.qml"
    }
    Loader {
        id: passwordLoader; anchors.fill: parent; z: 20
        active: win.passwordTarget !== null; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/PasswordPrompt.qml"
    }
    Loader {
        id: proxyDialogLoader; anchors.fill: parent; z: 28
        active: win.proxyDialogOpen; focus: active
        readonly property var rootController: win
        onLoaded: item.resetFocus()
        source: "qrc:/ProxyDialog.qml"
    }
    // Non-blocking degraded proxy banner
    Rectangle {
        visible: !!(win.snapshot.proxy && win.snapshot.proxy.degraded) && !win.proxyDialogOpen
        z: 24
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 10
        height: 36
        width: Math.min(parent.width - 140, degradedRow.implicitWidth + 24)
        radius: 10
        color: win.cWarningTint
        border.width: 1
        border.color: win.cWarning
        Row {
            id: degradedRow
            anchors.centerIn: parent
            spacing: 10
            Label {
                anchors.verticalCenter: parent.verticalCenter
                font.pixelSize: 12; font.weight: Font.DemiBold; color: win.cWarning
                text: "代理不可用，已临时降级直连"
            }
            Action {
                height: 24; width: 68; label: "重新测试"
                onClicked: if (typeof bridge.proxyRetry === "function") bridge.proxyRetry()
            }
            Action {
                height: 24; width: 68; label: "代理设置"
                onClicked: win.proxyDialogOpen = true
            }
        }
    }
    Rectangle {
        visible: win.hoverTip !== ""
        z: 60
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 14
        height: 28
        width: Math.min(parent.width - 40, tipLabel.implicitWidth + 20)
        radius: 7
        color: win.darkTheme ? "#1F242C" : "#161A1F"
        border.width: 1
        border.color: win.darkTheme ? "#363E4A" : "#2A313A"
        Label {
            id: tipLabel
            anchors.centerIn: parent
            text: win.hoverTip
            color: "#F3F6F8"
            font.pixelSize: 11
            font.weight: Font.Medium
        }
    }
}
