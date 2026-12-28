import QtQuick

// Unified 1.5px geometric rounded-stroke icon glyph rendered cleanly via Canvas.
Canvas {
    id: glyph
    property string iconName: ""
    property color glyphColor: rootController ? rootController.ink : "#EDF1F2"
    property real strokeScale: 1.65
    width: 18
    height: 18
    antialiasing: true
    renderStrategy: Canvas.Cooperative

    onIconNameChanged: requestPaint()
    onGlyphColorChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        const s = Math.min(width, height) / 24.0
        ctx.scale(s, s)
        ctx.strokeStyle = glyphColor.toString()
        ctx.fillStyle = glyphColor.toString()
        ctx.lineWidth = strokeScale
        ctx.lineCap = "round"
        ctx.lineJoin = "round"

        function rr(x, y, w, h, r) {
            ctx.beginPath()
            ctx.moveTo(x + r, y)
            ctx.lineTo(x + w - r, y)
            ctx.quadraticCurveTo(x + w, y, x + w, y + r)
            ctx.lineTo(x + w, y + h - r)
            ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h)
            ctx.lineTo(x + r, y + h)
            ctx.quadraticCurveTo(x, y + h, x, y + h - r)
            ctx.lineTo(x, y + r)
            ctx.quadraticCurveTo(x, y, x + r, y)
            ctx.closePath()
            ctx.stroke()
        }
        function seg(x1, y1, x2, y2) {
            ctx.beginPath()
            ctx.moveTo(x1, y1)
            ctx.lineTo(x2, y2)
            ctx.stroke()
        }
        function circ(cx, cy, r, fill) {
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, Math.PI * 2)
            if (fill) ctx.fill()
            else ctx.stroke()
        }

        switch (iconName) {
        case "windows":
            rr(3.5, 4.5, 7, 6.5, 1.0); rr(13.5, 4.5, 7, 6.5, 1.0)
            rr(3.5, 13.5, 7, 6, 1.0); rr(13.5, 13.5, 7, 6, 1.0)
            break
        case "macos":
            rr(3, 4, 18, 12.5, 2.0); seg(8, 20, 16, 20); seg(12, 16.5, 12, 20)
            break
        case "android":
            ctx.beginPath()
            ctx.arc(12, 11.5, 5.5, Math.PI, 0, false)
            ctx.lineTo(17.5, 16.5); ctx.quadraticCurveTo(17.5, 18.5, 15.5, 18.5)
            ctx.lineTo(8.5, 18.5); ctx.quadraticCurveTo(6.5, 18.5, 6.5, 16.5)
            ctx.closePath(); ctx.stroke()
            seg(8.5, 7, 7, 4.5); seg(15.5, 7, 17, 4.5); seg(6.5, 12, 17.5, 12)
            circ(9.6, 10.1, 0.7, true); circ(14.4, 10.1, 0.7, true)
            break
        case "ios":
            rr(6.5, 2.5, 11, 19, 2.5); seg(10.5, 5.5, 13.5, 5.5); seg(11.1, 18.3, 12.9, 18.3)
            break
        case "grid":
            rr(3.5, 3.5, 7, 7, 1.8); rr(13.5, 3.5, 7, 7, 1.8)
            rr(3.5, 13.5, 7, 7, 1.8); rr(13.5, 13.5, 7, 7, 1.8)
            break
        case "transfer":
            seg(6, 7.5, 18.5, 7.5); seg(15, 4.2, 18.5, 7.5); seg(15, 10.8, 18.5, 7.5)
            seg(18, 16.5, 5.5, 16.5); seg(9, 13.2, 5.5, 16.5); seg(9, 19.8, 5.5, 16.5)
            break
        case "history":
            ctx.beginPath()
            ctx.arc(12, 12, 8.0, -Math.PI * 0.75, Math.PI * 1.12, false)
            ctx.stroke()
            seg(3.8, 4.5, 3.8, 8.8); seg(3.8, 8.8, 8.1, 8.8)
            seg(12, 8, 12, 12.2); seg(12, 12.2, 14.8, 13.8)
            break
        case "settings":
            circ(12, 12, 3.0, false)
            circ(12, 12, 7.3, false)
            for (let i = 0; i < 8; ++i) {
                const a = i * Math.PI / 4
                seg(12 + Math.cos(a) * 7.3, 12 + Math.sin(a) * 7.3, 12 + Math.cos(a) * 9.5, 12 + Math.sin(a) * 9.5)
            }
            break
        case "logout":
            ctx.beginPath()
            ctx.moveTo(9, 20); ctx.lineTo(5.5, 20); ctx.quadraticCurveTo(3.5, 20, 3.5, 18)
            ctx.lineTo(3.5, 6); ctx.quadraticCurveTo(3.5, 4, 5.5, 4); ctx.lineTo(9, 4)
            ctx.stroke()
            seg(10, 12, 20, 12); seg(16, 7.5, 20.5, 12); seg(16, 16.5, 20.5, 12)
            break
        case "copy":
            rr(9, 9, 11, 11, 2.0)
            ctx.beginPath()
            ctx.moveTo(5, 15); ctx.lineTo(4.5, 15); ctx.quadraticCurveTo(3, 15, 3, 13.5)
            ctx.lineTo(3, 4.5); ctx.quadraticCurveTo(3, 3, 4.5, 3); ctx.lineTo(13.5, 3)
            ctx.quadraticCurveTo(15, 3, 15, 4.5); ctx.lineTo(15, 5)
            ctx.stroke()
            break
        case "check":
            ctx.beginPath()
            ctx.moveTo(5, 12.5); ctx.lineTo(9.4, 16.9); ctx.lineTo(19, 7.2)
            ctx.stroke()
            break
        case "refresh":
            ctx.beginPath()
            ctx.arc(12, 12, 7.6, -Math.PI * 0.15, Math.PI * 1.4, true)
            ctx.stroke()
            seg(19.6, 5.2, 19.6, 10.6); seg(14.6, 10.6, 19.6, 10.6)
            break
        case "search":
            circ(10.8, 10.8, 6.4, false); seg(19.6, 19.6, 15.6, 15.6)
            break
        case "filter":
            ctx.beginPath()
            ctx.moveTo(4, 5.5); ctx.lineTo(20, 5.5); ctx.lineTo(13.8, 12.6)
            ctx.lineTo(13.8, 18); ctx.lineTo(10.2, 19.5); ctx.lineTo(10.2, 12.6)
            ctx.closePath(); ctx.stroke()
            break
        case "pencil":
            ctx.beginPath()
            ctx.moveTo(4, 20); ctx.lineTo(5.2, 15.6); ctx.lineTo(16.2, 4.6)
            ctx.lineTo(19.4, 7.8); ctx.lineTo(8.4, 18.8); ctx.closePath(); ctx.stroke()
            seg(14, 6.8, 17.2, 10)
            break
        case "plug":
            seg(12, 20.5, 12, 16.2); seg(9, 7, 9, 3.8); seg(15, 7, 15, 3.8)
            ctx.beginPath()
            ctx.moveTo(6.5, 7); ctx.lineTo(17.5, 7); ctx.lineTo(17.5, 11)
            ctx.arc(12, 11, 5.5, 0, Math.PI, false); ctx.closePath(); ctx.stroke()
            break
        case "connect":
            seg(7, 17, 17, 7); seg(9.2, 7, 17, 7); seg(17, 7, 17, 14.8)
            break
        case "fileUp":
            ctx.beginPath()
            ctx.moveTo(14, 3.5); ctx.lineTo(7, 3.5); ctx.quadraticCurveTo(5, 3.5, 5, 5.5)
            ctx.lineTo(5, 18.5); ctx.quadraticCurveTo(5, 20.5, 7, 20.5); ctx.lineTo(17, 20.5)
            ctx.quadraticCurveTo(19, 20.5, 19, 18.5); ctx.lineTo(19, 8.5); ctx.closePath(); ctx.stroke()
            seg(14, 3.5, 14, 8.5); seg(14, 8.5, 19, 8.5)
            seg(12, 16.8, 12, 11.4); seg(9.7, 13.7, 12, 11.4); seg(14.3, 13.7, 12, 11.4)
            break
        case "folderUp":
            ctx.beginPath()
            ctx.moveTo(3.5, 7.5); ctx.quadraticCurveTo(3.5, 5.5, 5.5, 5.5); ctx.lineTo(9.5, 5.5)
            ctx.lineTo(11.3, 7.5); ctx.lineTo(18.5, 7.5); ctx.quadraticCurveTo(20.5, 7.5, 20.5, 9.5)
            ctx.lineTo(20.5, 17); ctx.quadraticCurveTo(20.5, 19, 18.5, 19); ctx.lineTo(5.5, 19)
            ctx.quadraticCurveTo(3.5, 19, 3.5, 17); ctx.closePath(); ctx.stroke()
            seg(12, 16.2, 12, 11.2); seg(9.8, 13.4, 12, 11.2); seg(14.2, 13.4, 12, 11.2)
            break
        case "folderOpen":
            ctx.beginPath()
            ctx.moveTo(3.5, 17.5); ctx.lineTo(3.5, 7.2); ctx.quadraticCurveTo(3.5, 5.5, 5.2, 5.5)
            ctx.lineTo(9.4, 5.5); ctx.lineTo(11.2, 7.5); ctx.lineTo(18.2, 7.5)
            ctx.quadraticCurveTo(19.8, 7.5, 19.8, 9.2); ctx.lineTo(19.8, 10.6); ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(3.6, 17.8); ctx.lineTo(5.8, 10.8); ctx.lineTo(20.8, 10.8)
            ctx.lineTo(18.6, 17.8); ctx.closePath(); ctx.stroke()
            break
        case "pause":
            rr(6.5, 5, 3.8, 14, 1.0); rr(13.7, 5, 3.8, 14, 1.0)
            break
        case "play":
            ctx.beginPath()
            ctx.moveTo(7.5, 5.5); ctx.lineTo(18.5, 12); ctx.lineTo(7.5, 18.5); ctx.closePath(); ctx.stroke()
            break
        case "close":
            seg(6, 6, 18, 18); seg(18, 6, 6, 18)
            break
        case "link":
            seg(9.8, 14.2, 14.2, 9.8)
            rr(4.2, 11.0, 8.6, 6.4, 3.2)
            rr(11.2, 6.6, 8.6, 6.4, 3.2)
            break
        case "clipboard":
            rr(8.5, 3.5, 7, 3.2, 1.0)
            rr(5, 5.2, 14, 15.3, 1.8)
            break
        case "shield":
            ctx.beginPath()
            ctx.moveTo(12, 3.2); ctx.lineTo(19, 6); ctx.lineTo(19, 11.4)
            ctx.quadraticCurveTo(19, 17.4, 12, 20.6); ctx.quadraticCurveTo(5, 17.4, 5, 11.4)
            ctx.lineTo(5, 6); ctx.closePath(); ctx.stroke()
            seg(9.2, 12, 11.3, 14.1); seg(11.3, 14.1, 15.2, 9.9)
            break
        case "lock":
            rr(5, 10.5, 14, 10, 2.0)
            ctx.beginPath()
            ctx.arc(12, 10.5, 3.5, Math.PI, 0, false); ctx.stroke()
            break
        case "unlock":
            rr(5, 10.5, 14, 10, 2.0)
            ctx.beginPath()
            ctx.arc(12, 10.2, 3.5, Math.PI, -0.35, false); ctx.stroke()
            break
        case "eye":
            ctx.beginPath()
            ctx.moveTo(2.6, 12); ctx.quadraticCurveTo(12, 3.5, 21.4, 12)
            ctx.quadraticCurveTo(12, 20.5, 2.6, 12); ctx.stroke()
            circ(12, 12, 2.6, false)
            break
        case "eyeOff":
            ctx.beginPath()
            ctx.moveTo(2.6, 12); ctx.quadraticCurveTo(12, 3.5, 21.4, 12)
            ctx.quadraticCurveTo(12, 20.5, 2.6, 12); ctx.stroke()
            seg(4, 4, 20, 20)
            break
        case "sun":
            circ(12, 12, 4.0, false)
            for (let i = 0; i < 8; ++i) {
                const a = i * Math.PI / 4
                seg(12 + Math.cos(a) * 6.8, 12 + Math.sin(a) * 6.8, 12 + Math.cos(a) * 9.0, 12 + Math.sin(a) * 9.0)
            }
            break
        case "moon":
            ctx.beginPath()
            ctx.arc(12.2, 12.2, 7.6, Math.PI * 0.68, Math.PI * 2.05, false)
            ctx.quadraticCurveTo(12.4, 11.4, 12.2 + Math.cos(Math.PI * 0.68) * 7.6, 12.2 + Math.sin(Math.PI * 0.68) * 7.6)
            ctx.stroke()
            break
        case "activity":
            ctx.beginPath()
            ctx.moveTo(3, 12); ctx.lineTo(7, 12); ctx.lineTo(9.5, 6); ctx.lineTo(13.5, 18)
            ctx.lineTo(16.2, 12); ctx.lineTo(21, 12); ctx.stroke()
            break
        case "palette":
            circ(12, 12, 8.2, false)
            circ(8.6, 10.6, 1.0, true); circ(11.6, 7.8, 1.0, true); circ(15.2, 8.6, 1.0, true)
            break
        case "stop":
            rr(6.5, 6.5, 11, 11, 2.0)
            break
        case "trash":
            seg(4.5, 6.5, 19.5, 6.5); rr(9.2, 3.8, 5.6, 2.7, 0.8)
            ctx.beginPath()
            ctx.moveTo(6.5, 6.5); ctx.lineTo(7.4, 18.8); ctx.quadraticCurveTo(7.5, 20.4, 9.2, 20.4)
            ctx.lineTo(14.8, 20.4); ctx.quadraticCurveTo(16.5, 20.4, 16.6, 18.8); ctx.lineTo(17.5, 6.5)
            ctx.stroke()
            break
        case "info":
            circ(12, 12, 8.4, false); seg(12, 11.2, 12, 16.2); circ(12, 8.1, 0.7, true)
            break
        case "globe":
            circ(12, 12, 8.5, false)
            seg(3.5, 12, 20.5, 12)
            ctx.beginPath()
            ctx.moveTo(12, 3.5); ctx.quadraticCurveTo(16.8, 12, 12, 20.5)
            ctx.quadraticCurveTo(7.2, 12, 12, 3.5); ctx.stroke()
            break
        }
    }
}
