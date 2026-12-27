@file:OptIn(ExperimentalTestApi::class, kotlinx.coroutines.ExperimentalCoroutinesApi::class)

package io.github.ankidesk.feature.session

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.TouchInjectionScope
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.v2.runComposeUiTest
import androidx.compose.ui.unit.IntSize
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteTouchKind
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w600dp-h600dp-mdpi")
class SessionDirectGestureOwnershipTest {
    @Test
    fun decodedGeometryRejectsPendingDirectTap() = staleGesture(DirectGesture.Tap, GeometryChange.Decoded)

    @Test
    fun decodedGeometryRejectsPendingDirectHold() = staleGesture(DirectGesture.Hold, GeometryChange.Decoded)

    @Test
    fun decodedGeometryRejectsPendingDirectSwipe() = staleGesture(DirectGesture.Swipe, GeometryChange.Decoded)

    @Test
    fun observedGeometryRejectsPendingDirectTap() = staleGesture(DirectGesture.Tap, GeometryChange.Observed)

    @Test
    fun observedGeometryRejectsPendingDirectHold() = staleGesture(DirectGesture.Hold, GeometryChange.Observed)

    @Test
    fun observedGeometryRejectsPendingDirectSwipe() = staleGesture(DirectGesture.Swipe, GeometryChange.Observed)

    @Test
    fun replacementSessionRejectsPendingDirectTap() = staleGesture(DirectGesture.Tap, GeometryChange.Session)

    @Test
    fun decodedGeometryRejectsAlreadyEmittedTapAtAdmission() = queuedGesture(DirectGesture.Tap)

    @Test
    fun decodedGeometryRejectsAlreadyEmittedHoldAtAdmission() = queuedGesture(DirectGesture.Hold)

    @Test
    fun decodedGeometryRejectsAlreadyEmittedSwipeAtAdmission() = queuedGesture(DirectGesture.Swipe)
}

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w600dp-h600dp-mdpi")
class SessionDirectCleanupTest {
    @Test
    fun oldPictureCancellationCannotReleaseNewDragOrKey() = pictureCleanup(cancel = true)

    @Test
    fun oldPictureUpCannotReleaseNewDragOrKey() = pictureCleanup(cancel = false)

    @Test
    fun currentPictureCancellationReleasesHeldDragAndKey() = pictureCleanup(cancel = true, replaceGeometry = false)

    @Test
    fun freshDirectGesturesMapPaintedCoordinatesAndReleaseCurrentHolds() =
        runTest {
            val (controller, store) = directSession(backgroundScope)
            runCurrent()
            store.dispatch(SessionIntent.VideoSizeChanged(1080, 1920))
            runCurrent()
            runComposeUiTest {
                setContent {
                    Box(
                        Modifier.fillMaxSize().testTag("picture").remoteTouchInput(
                            SessionInputMode.Direct,
                            "rendered-handler",
                            { pictureGeometry },
                            { store.state.value },
                            store::dispatch,
                        ),
                    )
                }
                DirectGesture.entries.forEach { gesture ->
                    runOnIdle {
                        store.dispatch(SessionIntent.KeyHid(4, true))
                        runCurrent()
                    }
                    onNodeWithTag("picture").performTouchInput {
                        down(touchStart)
                        finish(gesture)
                    }
                    runOnIdle { runCurrent() }
                }
                runOnIdle {
                    assertEquals(
                        listOf(
                            RemoteInputCommand.TouchGesture(RemoteTouchKind.Tap, 0.2f, 0.8f, 0.2f, 0.8f, 0),
                            RemoteInputCommand.TouchGesture(RemoteTouchKind.LongPress, 0.2f, 0.8f, 0.2f, 0.8f, 650),
                            RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, 0.2f, 0.8f, 0.6f, 0.4f, 250),
                        ),
                        controller.sentInputs.filterIsInstance<RemoteInputCommand.TouchGesture>(),
                    )
                    assertEquals(listOf(true, false, true, false, true, false), controller.keyStates())
                }
            }
            store.close()
        }
}

private fun staleGesture(gesture: DirectGesture, change: GeometryChange) =
    runTest {
        val (controller, store) = directSession(backgroundScope)
        runCurrent()
        val emitted = mutableListOf<SessionIntent>()
        runComposeUiTest {
            setContent {
                // The store has processed geometry, but Compose has not cancelled the old handler yet.
                Box(
                    Modifier.fillMaxSize().testTag("picture").remoteTouchInput(
                        SessionInputMode.Direct,
                        "rendered-handler",
                        { pictureGeometry },
                        { store.state.value },
                        {
                            emitted += it
                            store.dispatch(it)
                        },
                    ),
                )
            }
            onNodeWithTag("picture").performTouchInput { down(touchStart) }
            runOnIdle {
                when (change) {
                    GeometryChange.Decoded -> {
                        store.dispatch(SessionIntent.VideoSizeChanged(1080, 1920))
                    }

                    GeometryChange.Observed -> {
                        controller.sessionState.value = controller.sessionState.value.copy(videoWidth = 1080, videoHeight = 1920)
                    }

                    GeometryChange.Session -> {
                        controller.sessionState.value = controller.sessionState.value.copy(sessionId = "s2")
                    }
                }
                runCurrent()
            }
            onNodeWithTag("picture").performTouchInput { finish(gesture) }
            runOnIdle {
                runCurrent()
                assertTrue(emitted.any { it.isDirectGesture() }, "Exercise real touch-UP emission before recomposition")
                assertEquals(emptyList(), controller.sentInputs, "A touch begun on old geometry must not reach native input")
                assertEquals(0.5f, store.state.value.cursorX)
                assertEquals(0.5f, store.state.value.cursorY)
            }
        }
        store.close()
    }

private fun queuedGesture(gesture: DirectGesture) =
    runTest {
        val (controller, store) = directSession(backgroundScope)
        runCurrent()
        val queued = mutableListOf<SessionIntent>()
        runComposeUiTest {
            setContent {
                Box(
                    Modifier.fillMaxSize().testTag("picture").remoteTouchInput(
                        SessionInputMode.Direct,
                        "rendered-handler",
                        { pictureGeometry },
                        { store.state.value },
                        queued::add,
                    ),
                )
            }
            onNodeWithTag("picture").performTouchInput {
                down(touchStart)
                finish(gesture)
            }
            runOnIdle {
                assertTrue(queued.any { it.isDirectGesture() })
                // Admission can happen after a size event, even when touch-UP preceded it.
                store.dispatch(SessionIntent.VideoSizeChanged(1080, 1920))
                queued.forEach(store::dispatch)
                runCurrent()
                assertEquals(emptyList(), controller.sentInputs, "Already emitted old coordinates need an admission fence")
            }
        }
        store.close()
    }

private fun pictureCleanup(cancel: Boolean, replaceGeometry: Boolean = true) =
    runTest {
        val (controller, store) = directSession(backgroundScope)
        runCurrent()
        val handlerKey = mutableStateOf(0)
        runComposeUiTest {
            setContent {
                Box(
                    Modifier.fillMaxSize().testTag("picture").remoteTouchInput(
                        SessionInputMode.Direct,
                        handlerKey.value,
                        { pictureGeometry },
                        { store.state.value },
                        store::dispatch,
                    ),
                )
            }
            runOnIdle {
                store.dispatch(SessionIntent.ToggleTrackpadDrag)
                store.dispatch(SessionIntent.KeyHid(4, true))
                runCurrent()
            }
            onNodeWithTag("picture").performTouchInput { down(touchStart) }
            runOnIdle {
                if (replaceGeometry) {
                    store.dispatch(SessionIntent.VideoSizeChanged(1080, 1920))
                    runCurrent()
                    assertEquals(listOf(true, false), controller.buttonStates())
                    assertEquals(listOf(true, false), controller.keyStates())
                    store.dispatch(SessionIntent.ToggleTrackpadDrag)
                    store.dispatch(SessionIntent.KeyHid(4, true))
                    runCurrent()
                }
                if (cancel) handlerKey.value++
            }
            onNodeWithTag("picture").performTouchInput { up() }
            runOnIdle {
                runCurrent()
                assertEquals(replaceGeometry, store.state.value.trackpadDragging, "Cleanup must release only its original owner's holds")
                val beforeRelease = if (replaceGeometry) listOf(true, false, true) else listOf(true, false)
                assertEquals(beforeRelease, controller.buttonStates())
                assertEquals(beforeRelease, controller.keyStates())
                store.dispatch(SessionIntent.ReleaseInputs)
                runCurrent()
                val afterRelease = if (replaceGeometry) listOf(true, false, true, false) else listOf(true, false)
                assertEquals(afterRelease, controller.buttonStates())
                assertEquals(afterRelease, controller.keyStates())
            }
        }
        store.close()
    }

private enum class DirectGesture { Tap, Hold, Swipe }

private enum class GeometryChange { Decoded, Observed, Session }

private val touchStart = Offset(150f, 420f)
private val pictureGeometry =
    ViewportGeometry(
        VideoViewport(50f, 100f, 500f, 400f),
        VideoViewport(50f, 100f, 500f, 400f),
        IntSize(600, 600),
    )

private fun TouchInjectionScope.finish(gesture: DirectGesture) {
    when (gesture) {
        DirectGesture.Tap -> advanceEventTime(50)
        DirectGesture.Hold -> advanceEventTime(700)
        DirectGesture.Swipe -> moveTo(Offset(350f, 260f), delayMillis = 250)
    }
    up()
}

private fun SessionIntent.isDirectGesture(): Boolean =
    this is SessionIntent.DirectTap || this is SessionIntent.DirectLongPress || this is SessionIntent.DirectSwipe

private fun RecordingRemoteController.buttonStates() = sentInputs.filterIsInstance<RemoteInputCommand.MouseButton>().map { it.down }

private fun RecordingRemoteController.keyStates() = sentInputs.filterIsInstance<RemoteInputCommand.Key>().map { it.down }

private fun directSession(scope: CoroutineScope): Pair<RecordingRemoteController, SessionStore> {
    val controller = RecordingRemoteController()
    controller.sessionState.value = controller.sessionState.value.copy(videoWidth = 1920, videoHeight = 1080)
    val store =
        SessionStore(
            ObserveRemoteSessionUseCase(controller),
            SendRemoteInputUseCase(controller),
            DisconnectRemoteSessionUseCase(controller),
            scope = scope,
        )
    store.dispatch(SessionIntent.Start)
    return controller to store
}
