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
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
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
