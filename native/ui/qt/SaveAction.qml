import QtQuick

// Keep the form alive until the Agent confirms this exact local write. A
// late receipt from another popup, device or request cannot close this one.
Action {
    id: save
    required property string owner
    required property var receipt
    required property bool valid
    property string pending: ""
    property string errorText: ""
    readonly property bool busy: pending !== ""
    signal committed()
    label: busy ? "保存中…" : "保存"
    iconName: busy ? "" : "check"
    iconSize: 14
    enabled: valid && !busy
    opacity: enabled ? 1 : 0.55
    filled: true
    function track(request) {
        errorText = request ? "" : "请激活窗口后重试。"
        pending = request || ""
        if (busy) timeout.restart()
    }
    onReceiptChanged: {
        if (!busy || !receipt || receipt.owner !== owner || receipt.request !== pending) return
        timeout.stop()
        pending = ""
        if (receipt.status === "saved") committed()
        else if (receipt.status === "stale") errorText = "连接已变化，请重新打开设置。"
        else if (receipt.status === "invalid") errorText = "设置无效，请检查后重试。"
        else errorText = "未能保存，请检查本机存储后重试。"
    }
    Timer {
        id: timeout; interval: 8000
        onTriggered: {
            save.pending = ""
            save.errorText = "未收到确认，请重新打开设置核对。"
        }
    }
}
