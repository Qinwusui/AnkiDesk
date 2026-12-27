package io.github.ankidesk.feature.session

import kotlin.math.max
import kotlin.math.min

/** Scale and translation in viewport pixels, about the centre of the available image area. */
data class ViewTransform(val zoom: Float = 1f, val panX: Float = 0f, val panY: Float = 0f)

data class TrackpadSize(val width: Float, val height: Float)

object SessionViewTransform {
    const val PANEL_WIDTH = 500f
    const val PANEL_HEIGHT = 420f
    const val MAX_ZOOM = 4f

    fun panelSize(availableWidth: Float, availableHeight: Float): TrackpadSize {
        val scale = min(1f, min(availableWidth.coerceAtLeast(0f) / PANEL_WIDTH, availableHeight.coerceAtLeast(0f) / PANEL_HEIGHT))
        return TrackpadSize(PANEL_WIDTH * scale, PANEL_HEIGHT * scale)
    }

    fun clamp(value: ViewTransform, fit: VideoViewport, width: Float, height: Float, bottomInset: Float = 0f): ViewTransform {
        val zoom = value.zoom.coerceIn(1f, MAX_ZOOM)
        val maxX = max(0f, (fit.width * zoom - width) / 2f)
        val baseTop = height / 2f + (fit.top - height / 2f) * zoom
        val baseBottom = baseTop + fit.height * zoom
        val visibleH = (height - bottomInset.coerceAtLeast(0f)).coerceAtLeast(0f)
        val maxPanY = max(0f, -baseTop)
        val minPanY = min(0f, visibleH - baseBottom)
        return ViewTransform(zoom, value.panX.coerceIn(-maxX, maxX), value.panY.coerceIn(minPanY, maxPanY))
    }

    fun painted(fit: VideoViewport, transform: ViewTransform, width: Float, height: Float): VideoViewport =
        VideoViewport(
            width / 2f + (fit.left - width / 2f) * transform.zoom + transform.panX,
            height / 2f + (fit.top - height / 2f) * transform.zoom + transform.panY,
            fit.width * transform.zoom,
            fit.height * transform.zoom,
        )

    fun gesture(
        value: ViewTransform,
        fit: VideoViewport,
        width: Float,
        height: Float,
        centroidX: Float,
        centroidY: Float,
        scale: Float,
        deltaX: Float,
        deltaY: Float,
        bottomInset: Float = 0f,
    ): ViewTransform {
        val zoom = (value.zoom * scale).coerceIn(1f, MAX_ZOOM)
        val ratio = zoom / value.zoom
        return clamp(
            ViewTransform(
                zoom,
                (value.panX - (centroidX - width / 2f)) * ratio + centroidX - width / 2f + deltaX,
                (value.panY - (centroidY - height / 2f)) * ratio + centroidY - height / 2f + deltaY,
            ),
            fit,
            width,
            height,
            bottomInset,
        )
    }

    fun ensurePointVisible(
        value: ViewTransform,
        fit: VideoViewport,
        width: Float,
        height: Float,
        normY: Float,
        bottomInset: Float,
        marginPx: Float = 24f,
    ): ViewTransform {
        if (bottomInset <= 0f || height <= 0f) return clamp(value, fit, width, height, 0f)
        val clamped = clamp(value, fit, width, height, bottomInset)
        val visibleH = (height - bottomInset).coerceAtLeast(0f)
        if (visibleH <= 0f) return clamped
        val painted = painted(fit, clamped, width, height)
        val cursorY = painted.top + normY.coerceIn(0f, 1f) * painted.height
        val safeMargin = min(marginPx.coerceAtLeast(0f), visibleH * 0.25f)
        val deltaY =
            when {
                cursorY > visibleH - safeMargin -> (visibleH - safeMargin) - cursorY
                cursorY < safeMargin -> safeMargin - cursorY
                else -> 0f
            }
        return if (deltaY == 0f) clamped else clamp(clamped.copy(panY = clamped.panY + deltaY), fit, width, height, bottomInset)
    }
}
