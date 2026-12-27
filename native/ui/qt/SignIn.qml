import QtQuick

Rectangle {
    id: root
    required property var snapshot
    property string action: "login"
    property bool submitting: false
    property int lastResult: -1
    property int retrySeconds: 0
    property bool completed: false
    readonly property bool busy: submitting || snapshot.status === "pending"
    readonly property bool verifying: action === "verify"
    readonly property bool checking: action === "check-upgrade"
    readonly property bool reviewing: snapshot.status === "review-upgrade" && !!snapshot.review
    property string reviewId: ""
    property string reviewNonce: ""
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
    property string feedback: ""
    readonly property color ink: "#142D42"
    readonly property color muted: "#516C81"
    readonly property color accent: "#006E70"
    readonly property string caption: checking ? "迁移本机身份" : verifying ? "验证邮箱" : action === "register" ? "创建账号" : "登录"
    gradient: Gradient {
        GradientStop { position: 0; color: "#DDF2F5" }
        GradientStop { position: 1; color: "#F2F4FA" }
    }
    // Keep typed values across focus/re-render snapshots, but never across a
    // change of account or mode. The Agent alone owns the pending address.
    function applyResult() {
        if (!completed || snapshot.status === "pending") return
        if (snapshot.accountSequence !== undefined) {
            if (lastResult === snapshot.accountSequence) return
            lastResult = snapshot.accountSequence
        }
        submitting = false
        retrySeconds = snapshot.retrySeconds || 0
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
    function submit() {
        if (busy || reviewing || retrySeconds || (checking && !snapshot.canUpgrade)) return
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
        font.pixelSize: 14; color: root.ink; textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
    }
    component Entry: Rectangle {
        id: box
        required property string hint
        property alias edit: input
        width: parent.width; height: 43; radius: 10; color: "#FBFDFE"
        border.width: input.activeFocus ? 2 : 1
        border.color: input.activeFocus ? root.accent : "#CBDCE5"
        Caption { x: 14; height: parent.height; text: box.hint; color: root.muted; visible: !input.text }
        TextInput {
            id: input; anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
            activeFocusOnTab: true; clip: true; selectByMouse: true; font.pixelSize: 15
            verticalAlignment: TextInput.AlignVCenter; color: root.ink; enabled: !root.busy
            Accessible.name: box.hint
        }
    }
    component Button: Rectangle {
        id: btn
        required property string label
        property bool primary: false
        signal pressed()
        radius: 10; height: 42; activeFocusOnTab: true; enabled: !root.busy
        color: primary ? (mouse.containsMouse ? "#00565B" : root.accent) : "transparent"
        border.color: activeFocus ? "#3978C9" : "transparent"; border.width: 2
        Accessible.role: Accessible.Button; Accessible.name: label
        Accessible.onPressAction: pressed()
        Keys.onReturnPressed: pressed(); Keys.onSpacePressed: pressed()
        Caption { anchors.centerIn: parent; text: btn.label; color: btn.primary ? "white" : root.accent; font.weight: Font.DemiBold }
        MouseArea { id: mouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: btn.pressed() }
    }
    Rectangle {
        width: Math.min(parent.width-48, 460); height: 380; anchors.centerIn: parent
        color: "#E9FFFFFF"; border.color: "white"; radius: 24
        Column {
            visible: !root.reviewing
            enabled: visible
            anchors { fill: parent; leftMargin: 36; rightMargin: 36; topMargin: 28 } spacing: 11
            Row {
                spacing: 12
                Rectangle {
                    width: 40; height: 40; radius: 12; color: root.accent
                    Caption { anchors.centerIn: parent; text: "AD"; color: "white"; font.bold: true; font.pixelSize: 17 }
                }
                Caption { text: "AnkiDesk"; height: 40; font.pixelSize: 22; font.bold: true }
                Button { objectName: "chooseUpgrade"; visible: !!snapshot.canUpgrade && root.action === "login"
                    enabled: visible && !root.busy && !root.retrySeconds
                    width: 190; height: 40; label: "迁移本机身份"; onPressed: root.changeUpgradeMode() }
            }
            Caption { text: root.checking ? "先退出原客户端，再验证账号和本机身份" : root.caption
                font.pixelSize: root.checking ? 18 : 24; font.bold: true; height: 34 }
            Entry {
                id: email; edit.objectName: "email"; hint: "邮箱地址"; edit.maximumLength: 254; edit.readOnly: root.verifying
                edit.inputMethodHints: Qt.ImhEmailCharactersOnly
                edit.onAccepted: secret.edit.forceActiveFocus()
            }
            Entry {
                id: secret; edit.objectName: "secret"; hint: root.verifying ? "6 位验证码" : root.action === "register" ? "设置密码（至少 8 个字符）" : "账号密码"; edit.maximumLength: root.verifying ? 6 : 256
                edit.echoMode: root.verifying ? TextInput.Normal : TextInput.Password
                edit.inputMethodHints: root.verifying ? Qt.ImhDigitsOnly : Qt.ImhSensitiveData | Qt.ImhHiddenText | Qt.ImhNoPredictiveText
                edit.onAccepted: root.submit()
            }
            Caption { objectName: "authFeedback"; width: parent.width; height: 24
                text: snapshot.keychainBlocked ? "请点菜单栏 AD → 从钥匙串恢复本机身份" :
                      root.feedback || (root.checking ? "仅检查本机身份。未经确认，不保存或更改原资料。" : "")
                color: root.checking && !root.feedback ? root.muted : snapshot.status === "verify" ? root.accent : "#A63832"; font.pixelSize: 13 }
            Button { objectName: "submit"; width: parent.width; primary: true; enabled: !root.busy && !root.retrySeconds; opacity: enabled ? 1 : .62
                label: snapshot.keychainBlocked ? "等待本机授权" : root.busy ? "请稍候…" : root.retrySeconds ? "请在 " + root.retrySeconds + " 秒后重试" : root.checking ? "登录并检查本机" : root.verifying ? "验证并登录" : root.caption; onPressed: root.submit() }
            Button {
                objectName: "switchAccountAction"; width: parent.width; label: root.action === "login" ? "没有账号？创建账号" : root.verifying ? "未收到验证码？返回登录重新获取" : "返回登录"
                onPressed: root.switchMode()
            }
        }
        Column {
            visible: root.reviewing; enabled: visible
            anchors { fill: parent; leftMargin: 32; rightMargin: 32; topMargin: 29 } spacing: 12
            Caption { text: "确认迁移这台设备？"; font.pixelSize: 23; font.bold: true; height: 36 }
            Caption { width: parent.width; height: 22; text: "设备 ID · 请核对完整编号"; color: root.muted }
            Caption { objectName: "upgradeDevice"; width: parent.width; height: 24; color: root.accent
                text: root.reviewId; font.pixelSize: 15; font.weight: Font.DemiBold }
            Caption { width: parent.width; height: 119; wrapMode: Text.Wrap; elide: Text.ElideNone
                text: "保留设备 ID 和设备密钥，不转移旧登录令牌、访问密码、授权或文件任务。其他设备可能仍信任本机。\n\n如需回退，请先在本机注销并退出，再打开原客户端。原资料不会被改写。" }
            Caption { text: "60 秒内未确认将自动取消。"; color: root.muted; height: 21 }
            Row {
                spacing: 14
                Button { id: cancelUpgrade; objectName: "cancelUpgrade"; label: "取消"; width: 142
                    onPressed: root.decide(false) }
                Button { objectName: "confirmUpgrade"; label: "确认迁移并登录"; width: 228; primary: true
                    onPressed: root.decide(true) }
            }
            Keys.onEscapePressed: root.decide(false)
        }
    }
}
