import QtQuick

Rectangle {
    id: dlg
    required property var theme
    required property var captchaState
    signal cancelled()
    signal refreshRequested()
    signal submitVerify(string challengeId, int x, int durationMs, var trail)

    property real dragX: 0
    property bool dragging: false
    property real startMouseX: 0
    property real startMouseY: 0
    property double dragStartMs: 0
    property var trail: []
    property string lastChallengeId: ""

    readonly property int stageW: (captchaState && captchaState.width > 0) ? captchaState.width : 300
    readonly property int stageH: (captchaState && captchaState.height > 0) ? captchaState.height : 150
    readonly property int pieceSz: (captchaState && captchaState.pieceSize > 0) ? captchaState.pieceSize : 48
    readonly property int maxPieceX: Math.max(1, stageW - pieceSz)
    readonly property int maxThumbX: Math.max(1, stageW - 44)
    readonly property bool loading: !!(captchaState && captchaState.loading)
    readonly property bool hasChallenge: !!(captchaState && captchaState.challengeId && captchaState.bgPng && captchaState.piecePng)

    color: theme ? theme.cScrim : "#B806080A"

    function resetSlider() {
        dragging = false
        dragX = 0
        trail = []
    }

    onCaptchaStateChanged: {
        const cid = (captchaState && captchaState.challengeId) ? captchaState.challengeId : ""
        if (cid !== lastChallengeId) {
            lastChallengeId = cid
            resetSlider()
        }
    }

    MouseArea { anchors.fill: parent }

    Rectangle {
        width: 348
        height: cardCol.implicitHeight + 44
        anchors.centerIn: parent
        radius: 16
        color: dlg.theme ? dlg.theme.cSurface : "#FFFFFF"
        border.width: 1
        border.color: dlg.theme ? dlg.theme.cBorderStrong : "#CDD5DC"

        Column {
            id: cardCol
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
            anchors.margins: 22
            spacing: 12

            Text {
                text: "完成安全验证"
                font.pixelSize: 17; font.bold: true
                color: dlg.theme ? dlg.theme.ink : "#111619"
            }

            Rectangle {
                width: dlg.stageW; height: dlg.stageH
                anchors.horizontalCenter: parent.horizontalCenter
                radius: 10; clip: true
                color: dlg.theme ? dlg.theme.cInput : "#F1F4F6"
                border.width: 1
                border.color: dlg.theme ? dlg.theme.cBorder : "#E2E7EB"

                Image {
                    anchors.fill: parent
                    visible: dlg.hasChallenge
                    source: dlg.hasChallenge ? ("data:image/png;base64," + dlg.captchaState.bgPng) : ""
                    cache: false
                    smooth: true
                }
                Image {
                    x: dlg.dragX
                    y: dlg.captchaState ? dlg.captchaState.y : 0
                    width: dlg.pieceSz; height: dlg.pieceSz
                    visible: dlg.hasChallenge
                    source: dlg.hasChallenge ? ("data:image/png;base64," + dlg.captchaState.piecePng) : ""
                    cache: false
                    smooth: true
                }
                Text {
                    anchors.centerIn: parent
                    visible: !dlg.hasChallenge
                    text: dlg.loading ? "正在加载拼图…" : "点击“换一张”加载拼图"
                    font.pixelSize: 13
                    color: dlg.theme ? dlg.theme.muted : "#55626B"
                }
            }

            Rectangle {
                id: track
                width: dlg.stageW; height: 42
                anchors.horizontalCenter: parent.horizontalCenter
                radius: 9; clip: true
                color: dlg.theme ? dlg.theme.cInput : "#F1F4F6"
                border.width: 1
                border.color: dlg.theme ? dlg.theme.cBorderStrong : "#CDD5DC"

                readonly property real thumbX: (dlg.dragX / dlg.maxPieceX) * dlg.maxThumbX

                Rectangle {
                    x: 0; y: 0; height: parent.height
                    width: track.thumbX + 22
                    color: dlg.theme ? dlg.theme.cAccentTint : "#E7F5F3"
                }
                Text {
                    anchors.centerIn: parent
                    anchors.horizontalCenterOffset: 16
                    visible: !dlg.dragging && dlg.dragX === 0
                    text: "向右拖动滑块完成拼图"
                    font.pixelSize: 12
                    color: dlg.theme ? dlg.theme.muted : "#55626B"
                }
                Rectangle {
                    id: thumb
                    x: track.thumbX; y: 0; width: 44; height: 42; radius: 8
                    color: dlg.theme ? dlg.theme.teal : "#0C746C"
                    opacity: dlg.hasChallenge && !dlg.loading ? 1 : 0.55

                    Text {
                        anchors.centerIn: parent
                        text: "→"; font.pixelSize: 16; font.bold: true
                        color: dlg.theme ? dlg.theme.cOnAccent : "#FFFFFF"
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: dlg.hasChallenge && !dlg.loading
                        cursorShape: dlg.dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                        onPressed: mouse => {
                            const pt = thumb.mapToItem(track, mouse.x, mouse.y)
                            dlg.dragging = true
                            dlg.startMouseX = pt.x
                            dlg.startMouseY = pt.y
                            dlg.dragStartMs = Date.now()
                            dlg.dragX = 0
                            dlg.trail = [[0, 0, 0]]
                        }
                        onPositionChanged: mouse => {
                            if (!dlg.dragging) return
                            const pt = thumb.mapToItem(track, mouse.x, mouse.y)
                            const rawThumbDx = pt.x - dlg.startMouseX
                            const clampedThumb = Math.max(0, Math.min(dlg.maxThumbX, rawThumbDx))
                            const logicalX = (clampedThumb / dlg.maxThumbX) * dlg.maxPieceX
                            const dy = Math.round(pt.y - dlg.startMouseY)
                            const dt = Math.max(0, Math.round(Date.now() - dlg.dragStartMs))
                            dlg.dragX = logicalX
                            if (dlg.trail.length < 120) {
                                const next = dlg.trail.slice()
                                next.push([Math.round(logicalX), dy, dt])
                                dlg.trail = next
                            }
                        }
                        onReleased: {
                            if (!dlg.dragging) return
                            dlg.dragging = false
                            const duration = Math.max(0, Math.round(Date.now() - dlg.dragStartMs))
                            dlg.submitVerify(dlg.captchaState.challengeId, Math.round(dlg.dragX), duration, dlg.trail)
                        }
                        onCanceled: dlg.resetSlider()
                    }
                }
            }

            Text {
                width: parent.width
                height: 20
                visible: !!(dlg.captchaState && dlg.captchaState.error)
                text: (dlg.captchaState && dlg.captchaState.error) ? dlg.captchaState.error : ""
                font.pixelSize: 12
                color: dlg.theme ? dlg.theme.danger : "#C81E1E"
                elide: Text.ElideRight
            }

            Row {
                anchors.right: parent.right
                spacing: 10
                Action {
                    width: 80; height: 32; label: "换一张"
                    enabled: !dlg.loading
                    onClicked: { dlg.resetSlider(); dlg.refreshRequested() }
                }
                Action {
                    width: 72; height: 32; label: "取消"
                    onClicked: { dlg.resetSlider(); dlg.cancelled() }
                }
            }
        }
    }
}
