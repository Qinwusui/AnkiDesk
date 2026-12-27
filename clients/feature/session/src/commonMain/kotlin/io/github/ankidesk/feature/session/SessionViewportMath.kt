package io.github.ankidesk.feature.session

import kotlin.math.max
import kotlin.math.min

private const val HALF_DIVISOR = 2f
private const val MIN_NORM = 0f
private const val MAX_NORM = 1f

enum class DisplayScaleMode(val prefKey: String) {
    Fit("fit"),
    Fill("fill"),
    OneToOne("one_to_one"),
    ;

    companion object {
        fun fromKey(key: String?): DisplayScaleMode =
            entries.firstOrNull { it.prefKey == key?.lowercase() } ?: Fit
    }
}

data class VideoViewport(val left: Float, val top: Float, val width: Float, val height: Float)

data class NormalizedPoint(val x: Float, val y: Float)

object SessionViewportMath {
    fun computeAspectFitViewport(containerW: Float, containerH: Float, videoW: Int, videoH: Int): VideoViewport {
        val validContainer = containerW > MIN_NORM && containerH > MIN_NORM
        val validVideo = videoW > 0 && videoH > 0
        return if (!validContainer || !validVideo) {
            VideoViewport(MIN_NORM, MIN_NORM, containerW.coerceAtLeast(MIN_NORM), containerH.coerceAtLeast(MIN_NORM))
        } else {
            val scale = min(containerW / videoW.toFloat(), containerH / videoH.toFloat())
            val fitW = videoW * scale
            val fitH = videoH * scale
            val left = (containerW - fitW) / HALF_DIVISOR
            val top = (containerH - fitH) / HALF_DIVISOR
            VideoViewport(left, top, fitW, fitH)
        }
    }

    fun computeViewport(containerW: Float, containerH: Float, videoW: Int, videoH: Int, mode: DisplayScaleMode): VideoViewport {
        val validContainer = containerW > MIN_NORM && containerH > MIN_NORM
        val validVideo = videoW > 0 && videoH > 0
        if (!validContainer || !validVideo) {
            return VideoViewport(MIN_NORM, MIN_NORM, containerW.coerceAtLeast(MIN_NORM), containerH.coerceAtLeast(MIN_NORM))
        }
        return when (mode) {
            DisplayScaleMode.Fit -> {
                computeAspectFitViewport(containerW, containerH, videoW, videoH)
            }

            DisplayScaleMode.Fill -> {
                val scale = max(containerW / videoW.toFloat(), containerH / videoH.toFloat())
                val w = videoW * scale
                val h = videoH * scale
                VideoViewport((containerW - w) / HALF_DIVISOR, (containerH - h) / HALF_DIVISOR, w, h)
            }

            DisplayScaleMode.OneToOne -> {
                val w = videoW.toFloat()
                val h = videoH.toFloat()
                VideoViewport((containerW - w) / HALF_DIVISOR, (containerH - h) / HALF_DIVISOR, w, h)
            }
        }
    }

    fun toNormalized(x: Float, y: Float, viewport: VideoViewport, clampInside: Boolean = true): NormalizedPoint? {
        if (viewport.width <= MIN_NORM || viewport.height <= MIN_NORM) return null
        val rawX = (x - viewport.left) / viewport.width
        val rawY = (y - viewport.top) / viewport.height
        val inBounds = rawX in MIN_NORM..MAX_NORM && rawY in MIN_NORM..MAX_NORM
        return if (!clampInside && !inBounds) {
            null
        } else {
            NormalizedPoint(rawX.coerceIn(MIN_NORM, MAX_NORM), rawY.coerceIn(MIN_NORM, MAX_NORM))
        }
    }

    fun applyTrackpadDelta(curX: Float, curY: Float, deltaX: Float, deltaY: Float, viewportW: Float, viewportH: Float): NormalizedPoint {
        val normDx = if (viewportW > MIN_NORM) deltaX / viewportW else MIN_NORM
        val normDy = if (viewportH > MIN_NORM) deltaY / viewportH else MIN_NORM
        return NormalizedPoint((curX + normDx).coerceIn(MIN_NORM, MAX_NORM), (curY + normDy).coerceIn(MIN_NORM, MAX_NORM))
    }
}
