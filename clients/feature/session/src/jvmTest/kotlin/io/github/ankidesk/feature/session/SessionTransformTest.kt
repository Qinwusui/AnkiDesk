package io.github.ankidesk.feature.session

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class SessionTransformTest {
    @Test fun panelUsesExactMaximumAndUniformlyFitsPortraitLandscapeAndIme() {
        assertEquals(TrackpadSize(500f, 420f), SessionViewTransform.panelSize(1000f, 1000f))
        listOf(336f to 720f, 720f to 300f, 336f to 160f).forEach { (w, h) ->
            val panel = SessionViewTransform.panelSize(w, h)
            assertEquals(500f / 420f, panel.width / panel.height, 0.001f)
            assertEquals(1f, maxOf(panel.width / w, panel.height / h), 0.001f)
        }
        assertEquals(TrackpadSize(0f, 0f), SessionViewTransform.panelSize(0f, 100f))
    }

    @Test fun inverseMatchesPaintedImageIncludingLetterboxZoomAndPan() {
        val fit = SessionViewportMath.computeAspectFitViewport(1000f, 1000f, 1600, 800)
        val painted = SessionViewTransform.painted(fit, ViewTransform(2f, 100f, 0f), 1000f, 1000f)
        assertEquals(VideoViewport(-400f, 0f, 2000f, 1000f), painted)
        assertEquals(NormalizedPoint(0.25f, 0.75f), SessionViewportMath.toNormalized(100f, 750f, painted, false))
        assertNull(SessionViewportMath.toNormalized(100f, -1f, painted, false))
    }

    @Test fun zoomAndPanAreBoundedAndFitResetsPan() {
        val fit = SessionViewportMath.computeAspectFitViewport(1000f, 1000f, 1600, 800)
        assertEquals(ViewTransform(4f, 1500f, -500f), SessionViewTransform.clamp(ViewTransform(8f, 5000f, -5000f), fit, 1000f, 1000f))
        assertEquals(ViewTransform(), SessionViewTransform.clamp(ViewTransform(0.3f, 50f, 200f), fit, 1000f, 1000f))
        val at = SessionViewTransform.gesture(ViewTransform(), fit, 1000f, 1000f, 600f, 500f, 2f, 0f, 0f)
        val p = SessionViewportMath.toNormalized(600f, 500f, SessionViewTransform.painted(fit, at, 1000f, 1000f))
        assertEquals(NormalizedPoint(0.6f, 0.5f), p)
    }

    @Test fun bottomInsetAllowsUpwardPanAtOneXZoomInLandscape() {
        val width = 817f
        val height = 375f
        val fit = SessionViewportMath.computeAspectFitViewport(width, height, 1920, 1080)
        assertEquals(0f, fit.top, 0.001f)
        assertEquals(height, fit.height, 0.001f)
        val lifted = SessionViewTransform.clamp(ViewTransform(1f, 0f, -180f), fit, width, height, bottomInset = 200f)
        assertEquals(-180f, lifted.panY, 0.001f)
        val overLifted = SessionViewTransform.clamp(ViewTransform(1f, 0f, -260f), fit, width, height, bottomInset = 200f)
        assertEquals(-200f, overLifted.panY, 0.001f)
        val tooLow = SessionViewTransform.clamp(ViewTransform(1f, 0f, 50f), fit, width, height, bottomInset = 200f)
        assertEquals(0f, tooLow.panY, 0.001f)
        val restored = SessionViewTransform.clamp(lifted, fit, width, height, bottomInset = 0f)
        assertEquals(0f, restored.panY, 0.001f)
    }

    @Test fun ensurePointVisibleLiftsBottomCursorAndLeavesVisibleCursorUnshifted() {
        val width = 817f
        val height = 375f
        val fit = SessionViewportMath.computeAspectFitViewport(width, height, 1920, 1080)
        val bottomInset = 200f
        val margin = 24f
        val lifted = SessionViewTransform.ensurePointVisible(ViewTransform(), fit, width, height, normY = 0.88f, bottomInset, margin)
        val liftedPainted = SessionViewTransform.painted(fit, lifted, width, height)
        val cursorScreenY = liftedPainted.top + 0.88f * liftedPainted.height
        assertEquals(height - bottomInset - margin, cursorScreenY, 0.5f)
        val visible = SessionViewTransform.ensurePointVisible(ViewTransform(), fit, width, height, normY = 0.15f, bottomInset, margin)
        assertEquals(0f, visible.panY, 0.001f)
        val clamped = SessionViewTransform.ensurePointVisible(ViewTransform(), fit, width, height, normY = 1f, bottomInset, margin)
        assertEquals(-bottomInset, clamped.panY, 0.001f)
    }

    @Test fun shrunkViewportAboveDockedBarFitsWholeScreenWithoutOcclusion() {
        val width = 817f
        val shrunkHeight = 341f
        listOf(2560 to 1600, 1920 to 1080).forEach { (videoW, videoH) ->
            val fit = SessionViewportMath.computeAspectFitViewport(width, shrunkHeight, videoW, videoH)
            assertEquals(0f, fit.top, 0.001f)
            assertEquals(shrunkHeight, fit.height, 0.001f)
            val bottom = SessionViewportMath.toNormalized(width / 2f, shrunkHeight - 1f, fit, clampInside = false)
            assertEquals(340f / 341f, bottom?.y ?: -1f, 0.001f)
        }
    }
}
