package io.github.ankidesk.feature.session

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.v2.runComposeUiTest
import androidx.compose.ui.unit.IntSize
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertTrue

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w600dp-h600dp-mdpi")
class SessionTrackpadGestureTest {
    @Test
    fun geometryChangeCancelsPendingTap() =
        runComposeUiTest {
            val state = mutableStateOf(activeTrackpad())
            val emitted = mutableListOf<SessionIntent>()
            val strings = sessionStrings(false)
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    Box(Modifier.fillMaxSize()) {
                        SessionTrackpad(state.value, strings, emitted::add, Modifier.align(Alignment.BottomEnd))
                    }
                }
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput { down(center) }
            runOnIdle {
                state.value = state.value.copy(videoWidth = 600, videoHeight = 800, videoGeometryRevision = 1)
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput { up() }
            runOnIdle {
                assertFalse(
                    emitted.actions().any { it == SessionIntent.TrackpadPrimaryTap || it == SessionIntent.TrackpadSecondaryTap },
                    "Releasing an old touch must not click the newly centered cursor",
                )
                assertTrue(
                    emitted.any {
                        it is SessionIntent.TrackpadInput && it.action == SessionIntent.ReleaseInputs &&
                            it.geometryRevision == 0
                    },
                    "Cancelled pad cleanup must retain its original geometry revision",
                )
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(center)
                up()
            }
            runOnIdle {
                assertTrue(
                    emitted.any {
                        it is SessionIntent.TrackpadInput && it.action == SessionIntent.TrackpadPrimaryTap &&
                            it.geometryRevision == 1
                    },
                    "A new touch should click using the new geometry revision",
                )
            }
        }

    @Test
    fun geometryChangeCancelsActiveDrag() = geometryChangeCancelsMovement(1)

    @Test
    fun geometryChangeCancelsActiveTwoFingerScroll() = geometryChangeCancelsMovement(2)

    @Test
    fun twoFingerScrollWithSpanDriftStaysLockedAndNeverZooms() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(250f, 200f))
                down(1, Offset(350f, 200f))
                moveTo(0, Offset(248f, 224f))
                moveTo(1, Offset(352f, 224f))
                moveTo(0, Offset(242f, 350f))
                moveTo(1, Offset(358f, 350f))
                up(0)
                up(1)
            }
            runOnIdle {
                assertTrue(emitted.actions().any { it is SessionIntent.TrackpadScroll }, "Should emit scroll events")
                assertFalse(emitted.any { it is SessionIntent.TransformView }, "Locked scroll must not zoom even after >15% drift")
            }
        }

    @Test
    fun closeTwoFingerScrollWithSmallWobbleNeverZooms() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(270f, 250f))
                down(1, Offset(330f, 250f))
                moveTo(0, Offset(268.5f, 270f))
                moveTo(1, Offset(331.5f, 270f))
                moveTo(0, Offset(268.5f, 340f))
                moveTo(1, Offset(331.5f, 340f))
                up(0)
                up(1)
            }
            runOnIdle {
                assertTrue(emitted.actions().any { it is SessionIntent.TrackpadScroll }, "Close-finger scroll should lock to scroll")
                assertFalse(emitted.any { it is SessionIntent.TransformView }, "3px wobble must not trigger zoom")
            }
        }

    @Test
    fun symmetricTwoFingerPinchZoomsAndNeverScrolls() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(240f, 300f))
                down(1, Offset(360f, 300f))
                moveTo(0, Offset(228f, 300f))
                moveTo(1, Offset(372f, 300f))
                moveTo(0, Offset(180f, 300f))
                moveTo(1, Offset(420f, 300f))
                up(0)
                up(1)
            }
            runOnIdle {
                val transforms = emitted.filterIsInstance<SessionIntent.TransformView>()
                assertTrue(transforms.isNotEmpty() && transforms.last().transform.zoom > 1f, "Symmetric pinch should zoom in")
                assertFalse(emitted.actions().any { it is SessionIntent.TrackpadScroll }, "Pinch must not leak scroll events")
            }
        }

    @Test
    fun oneFingerAnchoredPinchLocksToZoomAndNeverScrolls() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(250f, 300f))
                down(1, Offset(350f, 300f))
                moveTo(1, Offset(356f, 300f))
                moveTo(1, Offset(370f, 300f))
                moveTo(1, Offset(410f, 300f))
                up(0)
                up(1)
            }
            runOnIdle {
                val transforms = emitted.filterIsInstance<SessionIntent.TransformView>()
                assertTrue(transforms.isNotEmpty() && transforms.last().transform.zoom > 1f, "Anchored pinch should zoom in")
                assertFalse(emitted.actions().any { it is SessionIntent.TrackpadScroll }, "Anchored pinch must not leak scroll")
            }
        }

    @Test
    fun staggeredLiftAfterScrollOrPinchEmitsNoTrailingEvents() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(250f, 220f))
                down(1, Offset(350f, 220f))
                moveTo(0, Offset(250f, 260f))
                moveTo(1, Offset(350f, 260f))
            }
            runOnIdle {
                assertTrue(emitted.actions().any { it is SessionIntent.TrackpadScroll })
                emitted.clear()
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                up(1)
                moveTo(0, Offset(320f, 320f))
                up(0)
            }
            runOnIdle {
                assertTrue(emitted.isEmpty(), "Trailing single finger after scroll must emit nothing, got: $emitted")
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(240f, 300f))
                down(1, Offset(360f, 300f))
                moveTo(0, Offset(200f, 300f))
                moveTo(1, Offset(400f, 300f))
            }
            runOnIdle {
                assertTrue(emitted.any { it is SessionIntent.TransformView })
                emitted.clear()
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                up(0)
                moveTo(1, Offset(460f, 360f))
                up(1)
            }
            runOnIdle {
                assertTrue(emitted.isEmpty(), "Trailing single finger after pinch must emit nothing, got: $emitted")
            }
        }

    @Test
    fun staggeredTwoFingerTapEmitsSecondaryTapOnly() =
        runComposeUiTest {
            val emitted = fullScreenSurface()
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, Offset(280f, 300f))
                down(1, Offset(340f, 300f))
                up(1)
                up(0)
            }
            runOnIdle {
                assertTrue(
                    emitted.actions().singleOrNull() == SessionIntent.TrackpadSecondaryTap,
                    "Staggered 2-finger tap should emit only secondary tap, got: $emitted",
                )
            }
        }

    private fun androidx.compose.ui.test.ComposeUiTest.fullScreenSurface(): MutableList<SessionIntent> {
        val state = mutableStateOf(activeTrackpad())
        val emitted = mutableListOf<SessionIntent>()
        val strings = sessionStrings(false)
        val viewport = VideoViewport(0f, 131f, 600f, 338f)
        val geometry = ViewportGeometry(viewport, viewport, IntSize(600, 600))
        setContent {
            AnkiAppRoot(darkTheme = false) {
                Box(Modifier.fillMaxSize()) {
                    SessionTrackpad(
                        state.value,
                        strings,
                        { intent ->
                            emitted += intent
                            if (intent is SessionIntent.TransformView) {
                                state.value = state.value.copy(transform = intent.transform)
                            }
                        },
                        Modifier.fillMaxSize(),
                        geometry = { geometry },
                    )
                }
            }
        }
        return emitted
    }

    private fun geometryChangeCancelsMovement(fingers: Int) =
        runComposeUiTest {
            val state = mutableStateOf(activeTrackpad().copy(trackpadDragging = fingers == 1))
            val emitted = mutableListOf<SessionIntent>()
            val strings = sessionStrings(false)
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    Box(Modifier.fillMaxSize()) {
                        SessionTrackpad(state.value, strings, emitted::add, Modifier.align(Alignment.BottomEnd))
                    }
                }
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                down(0, center + Offset(-20f, 0f))
                if (fingers == 2) down(1, center + Offset(20f, 0f))
                moveTo(0, center + Offset(30f, 0f))
                if (fingers == 2) moveTo(1, center + Offset(70f, 0f))
            }
            runOnIdle {
                assertTrue(emitted.actions().any { it is SessionIntent.TrackpadMove || it is SessionIntent.TrackpadScroll })
                state.value = state.value.copy(videoWidth = 600, videoHeight = 800, videoGeometryRevision = 1, trackpadDragging = false)
                emitted.clear()
            }
            onNodeWithTag("session-trackpad-surface").performTouchInput {
                moveTo(0, center + Offset(80f, 0f))
                if (fingers == 2) moveTo(1, center + Offset(120f, 0f))
                if (fingers == 2) up(1)
                up(0)
            }
            runOnIdle {
                assertFalse(
                    emitted.actions().any { it is SessionIntent.TrackpadMove || it is SessionIntent.TrackpadScroll },
                    "Movement started on old geometry must stop",
                )
                assertTrue(
                    emitted.any {
                        it is SessionIntent.TrackpadInput && it.action == SessionIntent.ReleaseInputs &&
                            it.geometryRevision == 0
                    },
                    "Cancelled pad cleanup must retain its original geometry revision",
                )
            }
        }
}

private fun activeTrackpad() =
    SessionUiState(
        remote = RemoteSessionState(sessionId = "s1", phase = RemoteSessionPhase.Active),
        inputMode = SessionInputMode.Trackpad,
        videoWidth = 1920,
        videoHeight = 1080,
    )

private fun List<SessionIntent>.actions(): List<SessionIntent> = map { if (it is SessionIntent.TrackpadInput) it.action else it }
