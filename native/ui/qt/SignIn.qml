import QtQuick

Rectangle {
    id: root
    required property var snapshot
    readonly property var theme: (typeof rootController !== "undefined" && rootController) ? rootController : null
    property string action: "login"
    property bool submitting: false
    property int lastResult: -1
    property int retrySeconds: 0
    property int registerCooldown: 0
    property bool captchaDialogOpen: false
    property int lastCaptchaVerifiedSeq: 0
    property string pendingRegEmail: ""
    property string pendingRegSecret: ""
    property bool completed: false
    readonly property bool busy: submitting || snapshot.status === "pending"
    readonly property bool verifying: action === "verify"
    readonly property bool checking: action === "check-upgrade"
    readonly property bool reviewing: snapshot.status === "review-upgrade" && !!snapshot.review
    property string reviewId: ""
    property string reviewNonce: ""
    property bool showPwd: false
    property string feedback: ""

    readonly property color ink: theme ? theme.ink : "#EDF1F2"
    readonly property color muted: theme ? theme.muted : "#939FA6"
    readonly property color accent: theme ? theme.teal : "#14B8A6"
    readonly property string caption: checking ? "迁移本机身份" : verifying ? "验证邮箱" : action === "register" ? "创建账号" : "登录"

    color: theme ? theme.cCanvas : "#0D0F12"

    ParticleField {
        anchors.fill: parent
        darkTheme: root.theme ? root.theme.darkTheme : true
        z: 0
    }

    Action {
        objectName: "loginProxySettings"
        anchors.right: parent.right; anchors.rightMargin: 62; anchors.top: parent.top; anchors.topMargin: 16
        z: 2; width: 34; height: 34; iconOnly: true
        iconName: "settings"; iconSize: 16
        label: "代理设置"; tipText: (snapshot.proxy && snapshot.proxy.degraded) ? "代理不可用（点击设置）" : (snapshot.proxy && snapshot.proxy.mode !== "direct") ? "代理已启用" : "代理设置"
        onClicked: if (root.theme) root.theme.proxyDialogOpen = true
        Rectangle {
            visible: !!(root.snapshot.proxy && root.snapshot.proxy.mode !== "direct")
            width: 8; height: 8; radius: 4
            anchors.right: parent.right; anchors.top: parent.top
            anchors.rightMargin: 4; anchors.topMargin: 4
            color: (root.snapshot.proxy && root.snapshot.proxy.degraded)
                   ? (root.theme ? root.theme.cWarning : "#F59E0B")
                   : (root.theme ? root.theme.teal : "#14B8A6")
        }
    }
    Action {
        anchors.right: parent.right; anchors.rightMargin: 20; anchors.top: parent.top; anchors.topMargin: 16
        z: 2; width: 34; height: 34; iconOnly: true
        iconName: (root.theme ? root.theme.darkTheme : true) ? "sun" : "moon"; iconSize: 16
        label: "切换主题"; tipText: "切换深浅主题"
        onClicked: if (root.theme) root.theme.toggleTheme()
    }

    function decide(approve) {
        if (busy || !reviewing || !reviewNonce || reviewNonce !== snapshot.review.nonce ||
                reviewId !== snapshot.review.device) return
        submitting = true
        bridge.upgradeDecision(reviewId, reviewNonce, approve)
        reviewNonce = ""
    }
    function changeUpgradeMode() {
        if (busy || reviewing || !snapshot.canUpgrade || retrySeconds) return
        secret.edit.clear()
        feedback = ""
        action = checking ? "login" : "check-upgrade"
        if (email.edit.text) secret.edit.forceActiveFocus()
        else email.edit.forceActiveFocus()
    }
    function applyResult() {
        if (!completed) return
        if (snapshot.registerCooldownSeconds !== undefined && snapshot.registerCooldownSeconds > registerCooldown) {
            registerCooldown = snapshot.registerCooldownSeconds
        }
        if (captchaDialogOpen && snapshot.captcha && snapshot.captcha.verifiedSeq > lastCaptchaVerifiedSeq) {
            lastCaptchaVerifiedSeq = snapshot.captcha.verifiedSeq
            captchaDialogOpen = false
            const regEmail = pendingRegEmail
            const regSecret = pendingRegSecret
            pendingRegEmail = ""
            pendingRegSecret = ""
            if (regEmail && regSecret) {
                feedback = ""
                submitting = true
                bridge.authenticate("register", regEmail, regSecret)
                secret.edit.clear()
            }
            return
        }
        if (snapshot.status === "pending") return
        if (snapshot.accountSequence !== undefined) {
            if (lastResult === snapshot.accountSequence) return
            lastResult = snapshot.accountSequence
        }
        submitting = false
        retrySeconds = snapshot.retrySeconds || 0
        if (snapshot.registerCooldownSeconds !== undefined) {
            registerCooldown = snapshot.registerCooldownSeconds
        }
        reviewNonce = ""
        reviewId = ""
        if (snapshot.status === "review-upgrade" && snapshot.review) {
            reviewId = snapshot.review.device
            reviewNonce = snapshot.review.nonce
            secret.edit.clear()
            Qt.callLater(function() { if (root.reviewing && !root.busy) cancelUpgrade.forceActiveFocus() })
            return
        }
        if (snapshot.verificationEmail || snapshot.status === "verify") {
            action = "verify"
            if (snapshot.verificationEmail) email.edit.text = snapshot.verificationEmail
            secret.edit.clear()
            secret.edit.forceActiveFocus()
        } else if (snapshot.status === "login") {
            action = "login"
            secret.edit.clear()
            if (email.edit.text) secret.edit.forceActiveFocus()
            else email.edit.forceActiveFocus()
        }
        const messages = {
            "source-busy": "请先完全退出原客户端，再重新检查。",
            "source-invalid": "无法核对本机离线身份，未写入任何资料。",
            "source-cancelled": "已取消或超时，未迁移设备。",
            "source-changed": "资料已更改，请重新检查。",
            email: "请检查邮箱地址。",
            password: "密码至少 8 个字符，且不能超过 256 字节。",
            credentials: "邮箱或密码不正确，请重新输入。",
            code: "验证码无效或已过期，请使用最新邮件中的验证码。",
            limited: "尝试次数过多，请稍后重试。",
            unavailable: "连接失败，请检查网络后重试。",
            denied: "请求未获批准，请检查输入后重试。",
            "email-registered": "该邮箱已注册，请直接登录。",
            "captcha-required": "请先完成滑块拼图验证。",
            "captcha-failed": "滑块验证未通过，请重试。",
            verification: "请查看邮箱，输入最新的 6 位验证码。"
        }
        feedback = messages[snapshot.accountIssue || snapshot.status] ||
            (snapshot.status === "verify" ? messages.verification : "")
    }
    Component.onCompleted: { completed = true; applyResult() }
    onSnapshotChanged: applyResult()
    Timer {
        interval: 1000; repeat: true; running: root.retrySeconds > 0
        onTriggered: root.retrySeconds = Math.max(0, root.retrySeconds - 1)
    }
    Timer {
        interval: 1000; repeat: true; running: root.registerCooldown > 0
        onTriggered: root.registerCooldown = Math.max(0, root.registerCooldown - 1)
    }
    function submit() {
        if (busy || reviewing || retrySeconds || (checking && !snapshot.canUpgrade)) return
        if (action === "register" && registerCooldown > 0) {
            feedback = "请等待 " + registerCooldown + " 秒后再重新获取。"
            return
        }
        const address = email.edit.text.trim()
        if (!/^[^\s@]+@[^\s@]+$/.test(address) || !secret.edit.text.length) {
            feedback = "请输入有效的邮箱和" + (verifying ? "验证码。" : "密码。")
            return
        }
        if (action === "register" && Array.from(secret.edit.text).length < 8) {
            feedback = "密码至少需要 8 个字符。"
            return
        }
        if (verifying && !/^[0-9]{6}$/.test(secret.edit.text)) {
            feedback = "请输入 6 位数字验证码。"
            return
        }
        if (action === "register" && !snapshot.lab) {
            pendingRegEmail = address
            pendingRegSecret = secret.edit.text
            lastCaptchaVerifiedSeq = snapshot.captcha ? (snapshot.captcha.verifiedSeq || 0) : 0
            captchaDialogOpen = true
            bridge.captchaChallenge()
            return
        }
        feedback = ""
        submitting = true
        bridge.authenticate(action, address, secret.edit.text)
        secret.edit.clear()
    }
    function switchMode() {
        if (busy || reviewing) return
        if (checking) { changeUpgradeMode(); return }
        secret.edit.clear()
        feedback = ""
        if (verifying) {
            submitting = true
            bridge.cancelVerification(email.edit.text)
            return
        }
        retrySeconds = 0
        action = action === "login" ? "register" : "login"
        if (email.edit.text) secret.edit.forceActiveFocus()
        else email.edit.forceActiveFocus()
    }

    component Caption: Text {
        font.pixelSize: 13; color: root.ink; textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
    }
    component Entry: Rectangle {
        id: box
        required property string hint
        property int tailReserve: 14
        property alias edit: input
        width: parent.width; height: 40; radius: 8
        color: root.theme ? root.theme.cInput : "#101317"
        border.width: input.activeFocus ? 2 : 1
        border.color: input.activeFocus ? root.accent : (root.theme ? root.theme.cBorder : "#242931")
        Caption { x: 12; height: parent.height; text: box.hint; color: root.theme ? root.theme.cMuted2 : "#616D75"; visible: !input.text }
        TextInput {
            id: input
            anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: box.tailReserve
            activeFocusOnTab: true; clip: true; selectByMouse: true; font.pixelSize: 13
            verticalAlignment: TextInput.AlignVCenter; color: root.ink; enabled: !root.busy
            Accessible.name: box.hint
        }
    }
    component Button: Rectangle {
        id: btn
        required property string label
        property bool primary: false
        signal pressed()
        radius: 8; height: 38; activeFocusOnTab: true; enabled: !root.busy
        color: primary ? (mouse.containsMouse ? (root.theme ? root.theme.tealHover : "#2DD4BF") : root.accent) : "transparent"
        border.color: activeFocus ? root.accent : (primary ? root.accent : "transparent"); border.width: activeFocus ? 2 : 1
        Accessible.role: Accessible.Button; Accessible.name: label
        Accessible.onPressAction: pressed()
        Keys.onReturnPressed: pressed(); Keys.onSpacePressed: pressed()
        Caption {
            anchors.centerIn: parent; text: btn.label
            color: btn.primary ? (root.theme ? root.theme.cOnAccent : "#041A18") : root.accent
            font.weight: Font.DemiBold
        }
        MouseArea { id: mouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: btn.pressed() }
    }

    // 100% opaque matte centered auth card
    Rectangle {
        z: 1
        width: Math.min(parent.width - 48, 412); height: 376; anchors.centerIn: parent
        color: root.theme ? root.theme.cSurface : "#FFFFFF"
        border.width: 1
        border.color: root.theme ? root.theme.cBorder : "#E2E7EB"
        radius: 18

        Column {
            visible: !root.reviewing
            enabled: visible
            anchors { fill: parent; leftMargin: 28; rightMargin: 28; topMargin: 26 } spacing: 11
            Row {
                spacing: 10
                Rectangle {
                    width: 34; height: 34; radius: 9; color: root.accent
                    Caption { anchors.centerIn: parent; text: "AD"; color: root.theme ? root.theme.cOnAccent : "#041A18"; font.bold: true; font.pixelSize: 13 }
                }
                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    Caption { text: "AnkiDesk"; font.pixelSize: 16; font.bold: true }
                    Caption { text: "端到端加密 · 跨平台远程控制"; font.pixelSize: 11; color: root.muted }
                }
                Button {
                    objectName: "chooseUpgrade"
                    visible: !!snapshot.canUpgrade && root.action === "login"
                    enabled: visible && !root.busy && !root.retrySeconds
                    width: 120; height: 32; label: "迁移本机身份"; onPressed: root.changeUpgradeMode()
                }
            }
            Caption {
                text: root.checking ? "先退出原客户端，再验证账号和本机身份" : root.caption
                font.pixelSize: root.checking ? 14 : 19; font.bold: true; height: 28
            }
            Entry {
                id: email; edit.objectName: "email"; hint: "邮箱地址"; edit.maximumLength: 254; edit.readOnly: root.verifying
                edit.inputMethodHints: Qt.ImhEmailCharactersOnly
                edit.onAccepted: secret.edit.forceActiveFocus()
            }
            Item {
                width: parent.width; height: 40
                Entry {
                    id: secret; tailReserve: root.verifying ? 12 : 40
                    edit.objectName: "secret"
                    hint: root.verifying ? "6 位验证码" : root.action === "register" ? "设置密码（至少 8 个字符）" : "账号密码"
                    edit.maximumLength: root.verifying ? 6 : 256
                    edit.echoMode: root.verifying || root.showPwd ? TextInput.Normal : TextInput.Password
                    edit.inputMethodHints: root.verifying ? Qt.ImhDigitsOnly : Qt.ImhSensitiveData | Qt.ImhHiddenText | Qt.ImhNoPredictiveText
                    edit.onAccepted: root.submit()
                }
                Action {
                    visible: !root.verifying
                    anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                    width: 28; height: 28; iconOnly: true
                    iconName: root.showPwd ? "eyeOff" : "eye"; iconSize: 15
                    label: root.showPwd ? "隐藏密码" : "显示密码"
                    onClicked: root.showPwd = !root.showPwd
                }
            }
            Caption {
                objectName: "authFeedback"; width: parent.width; height: 22
                text: snapshot.keychainBlocked ? "请点菜单栏 AD → 从钥匙串恢复本机身份" :
                      root.feedback || (root.checking ? "仅检查本机身份。未经确认，不保存或更改原资料。" : "")
                color: root.checking && !root.feedback ? root.muted : snapshot.status === "verify" ? root.accent : (root.theme ? root.theme.danger : "#F87171")
                font.pixelSize: 12
            }
            Button {
                objectName: "submit"; width: parent.width; primary: true
                enabled: !root.busy && !root.retrySeconds && !(root.action === "register" && root.registerCooldown > 0)
                opacity: enabled ? 1 : .62
                label: snapshot.keychainBlocked ? "等待本机授权" :
                       root.busy ? "请稍候…" :
                       root.retrySeconds ? "请在 " + root.retrySeconds + " 秒后重试" :
                       (root.action === "register" && root.registerCooldown > 0) ? "请在 " + root.registerCooldown + " 秒后重试" :
                       root.checking ? "登录并检查本机" :
                       root.verifying ? "验证并登录" : root.caption
                onPressed: root.submit()
            }
            Button {
                objectName: "switchAccountAction"; width: parent.width; height: 32
                label: root.action === "login" ? "没有账号？创建账号" : root.verifying ? "未收到验证码？返回登录重新获取" : "返回登录"
                onPressed: root.switchMode()
            }
        }
        Column {
            visible: root.reviewing; enabled: visible
            anchors { fill: parent; leftMargin: 28; rightMargin: 28; topMargin: 26 } spacing: 11
            Caption { text: "确认迁移这台设备？"; font.pixelSize: 19; font.bold: true; height: 30 }
            Caption { width: parent.width; height: 20; text: "设备 ID · 请核对完整编号"; color: root.muted }
            Caption {
                objectName: "upgradeDevice"; width: parent.width; height: 22; color: root.accent
                text: root.reviewId; font.pixelSize: 13; font.weight: Font.DemiBold
            }
            Caption {
                width: parent.width; height: 118; wrapMode: Text.Wrap; elide: Text.ElideNone; color: root.muted
                text: "保留设备 ID 和设备密钥，不转移旧登录令牌、访问密码、授权或文件任务。其他设备可能仍信任本机。\n\n如需回退，请先在本机注销并退出，再打开原客户端。原资料不会被改写。"
            }
            Caption { text: "60 秒内未确认将自动取消。"; color: root.muted; height: 20 }
            Row {
                spacing: 12
                Button { id: cancelUpgrade; objectName: "cancelUpgrade"; label: "取消"; width: 124; onPressed: root.decide(false) }
                Button { objectName: "confirmUpgrade"; label: "确认迁移并登录"; width: 218; primary: true; onPressed: root.decide(true) }
            }
            Keys.onEscapePressed: root.decide(false)
        }
    }

    SliderCaptchaDialog {
        anchors.fill: parent
        z: 20
        visible: root.captchaDialogOpen
        theme: root.theme
        captchaState: root.snapshot.captcha || ({})
        onCancelled: {
            root.captchaDialogOpen = false
            root.pendingRegEmail = ""
            root.pendingRegSecret = ""
            bridge.captchaDismiss()
        }
        onRefreshRequested: bridge.captchaChallenge()
        onSubmitVerify: (challengeId, x, durationMs, trail) => bridge.captchaVerify(challengeId, x, durationMs, trail)
    }
}
