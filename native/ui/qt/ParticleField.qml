import QtQuick

// Subtle always-on falling bokeh / micro-snow background rendered underneath opaque matte cards.
// Automatically stays inert under the offscreen Qt platform so headless tests stay deterministic.
Canvas {
    id: field
    property bool darkTheme: true
    property var motes: []
    property int tick: 0
    readonly property bool animate: visible && Qt.platform.pluginName !== "offscreen"

    function resetMotes() {
        const w = Math.max(1, width)
        const h = Math.max(1, height)
        const count = Math.max(18, Math.min(44, Math.round((w * h) / 15000)))
        const list = []
        for (let i = 0; i < count; ++i) {
            const depth = ((i * 73) % 100) / 100.0
            list.push({
                x: Math.random() * w,
                y: Math.random() * h,
                r: 1.2 + depth * 2.1,
                vy: 0.24 + depth * 0.44,
                amp: 0.14 + Math.random() * 0.24,
                freq: 0.015 + Math.random() * 0.02,
                phase: Math.random() * Math.PI * 2,
                alpha: 0.12 + depth * 0.26,
                accent: i % 4 === 0
            })
        }
        motes = list
        requestPaint()
    }

    Component.onCompleted: resetMotes()
    onWidthChanged: if (width > 0 && height > 0) resetMotes()
    onHeightChanged: if (width > 0 && height > 0) resetMotes()
    onDarkThemeChanged: requestPaint()

    Timer {
        interval: 33
        repeat: true
        running: field.animate
        onTriggered: {
            const w = field.width
            const h = field.height
            if (w <= 0 || h <= 0) return
            field.tick += 1
            const list = field.motes
            for (let i = 0; i < list.length; ++i) {
                const p = list[i]
                p.y += p.vy
                p.x += Math.sin(field.tick * p.freq + p.phase) * p.amp
                if (p.y > h + 8) {
                    p.y = -6 - Math.random() * 16
                    p.x = Math.random() * w
                }
                if (p.x < -8) p.x = w + 6
                if (p.x > w + 8) p.x = -6
            }
            field.requestPaint()
        }
    }

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        const baseRgb = darkTheme ? "214, 244, 240" : "82, 118, 122"
        const accRgb = darkTheme ? "45, 212, 191" : "12, 116, 108"
        const list = motes
        for (let i = 0; i < list.length; ++i) {
            const p = list[i]
            const rgb = p.accent ? accRgb : baseRgb
            const rad = p.r * 2.2
            const g = ctx.createRadialGradient(p.x, p.y, 0, p.x, p.y, rad)
            g.addColorStop(0, "rgba(" + rgb + "," + p.alpha + ")")
            g.addColorStop(0.5, "rgba(" + rgb + "," + (p.alpha * 0.35) + ")")
            g.addColorStop(1, "rgba(" + rgb + ",0)")
            ctx.fillStyle = g
            ctx.beginPath()
            ctx.arc(p.x, p.y, rad, 0, Math.PI * 2)
            ctx.fill()
        }
    }
}
