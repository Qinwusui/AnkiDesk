package io.github.ankidesk.feature.session

import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class SessionGeometryChangeTest {
    @Test
    fun decodedGeometryChangeReleasesHeldInputAndResetsCursorAndView() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            store.dispatch(SessionIntent.VideoSizeChanged(600, 800))
            runCurrent()
            assertGeometryReset(ctrl, store, 600, 800)
        }

    @Test
    fun observedGeometryChangeReleasesHeldInputAndResetsCursorAndView() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 1200, videoHeight = 900)
            runCurrent()
            assertGeometryReset(ctrl, store, 1200, 900)
        }

    @Test
    fun unchangedDecodedGeometryKeepsHeldInputAndView() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            val before = store.state.value
            val sentBefore = ctrl.sentInputs.toList()
            store.dispatch(SessionIntent.VideoSizeChanged(1920, 1080))
            runCurrent()
            assertEquals(before, store.state.value)
            assertEquals(sentBefore, ctrl.sentInputs)
        }

    @Test
    fun unchangedObservedGeometryKeepsHeldInputAndView() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            val before = store.state.value
            val sentBefore = ctrl.sentInputs.toList()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(negotiatedCodec = "H264")
            runCurrent()
            assertEquals(before, store.state.value.copy(remote = before.remote))
            assertEquals(sentBefore, ctrl.sentInputs)
        }

    @Test
    fun decodedGeometryRejectsQueuedTransformFromOldGesture() =
        runTest {
            val (_, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            val oldGeometry = store.state.value.videoGeometryRevision
            store.dispatch(SessionIntent.VideoSizeChanged(600, 800))
            store.dispatch(SessionIntent.TransformView(ViewTransform(3f, 20f, 40f), oldGeometry))
            runCurrent()
            assertEquals(ViewTransform(), store.state.value.transform)
            assertTrue(store.state.value.videoGeometryRevision > oldGeometry)
        }

    @Test
    fun observedGeometryRejectsQueuedTransformFromOldGesture() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            val oldGeometry = store.state.value.videoGeometryRevision
            ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 1200, videoHeight = 900)
            runCurrent()
            store.dispatch(SessionIntent.TransformView(ViewTransform(3f, 20f, 40f), oldGeometry))
            runCurrent()
            assertEquals(ViewTransform(), store.state.value.transform)
            assertTrue(store.state.value.videoGeometryRevision > oldGeometry)
        }

    @Test
    fun unchangedRemoteMetadataDoesNotRestoreOlderGeometryAfterDecodedSizeChange() =
        runTest {
            val (ctrl, store) = heldGeometrySession(backgroundScope)
            runCurrent()
            store.dispatch(SessionIntent.VideoSizeChanged(600, 800))
            store.dispatch(SessionIntent.TrackpadMove(0.1f, 0.1f))
            runCurrent()
            val before = store.state.value
            val sentBefore = ctrl.sentInputs.toList()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(negotiatedCodec = "H264")
            runCurrent()
            assertEquals(before, store.state.value.copy(remote = before.remote))
            assertEquals(sentBefore, ctrl.sentInputs)
        }
}

private fun heldGeometrySession(scope: kotlinx.coroutines.CoroutineScope): Pair<RecordingRemoteController, SessionStore> {
    val ctrl = RecordingRemoteController()
    ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 1920, videoHeight = 1080)
    val store =
        SessionStore(
            ObserveRemoteSessionUseCase(ctrl),
            SendRemoteInputUseCase(ctrl),
            DisconnectRemoteSessionUseCase(ctrl),
            defaultTrackpad = true,
            scope = scope,
        )
    store.dispatch(SessionIntent.Start)
    store.dispatch(SessionIntent.PointerHover(0.2f, 0.8f))
    store.dispatch(SessionIntent.KeyHid(4, true))
    store.dispatch(SessionIntent.ToggleTrackpadDrag)
    store.dispatch(SessionIntent.TransformView(ViewTransform(3f, 20f, 40f)))
    return ctrl to store
}

private fun assertGeometryReset(ctrl: RecordingRemoteController, store: SessionStore, width: Int, height: Int) {
    val state = store.state.value
    assertEquals(width, state.videoWidth)
    assertEquals(height, state.videoHeight)
    assertEquals(ViewTransform(), state.transform)
    assertEquals(0.5f, state.cursorX)
    assertEquals(0.5f, state.cursorY)
    assertEquals(false, state.trackpadDragging)
    assertEquals(
        listOf(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, 0.2f, 0.8f), RemoteInputCommand.Key(4, false)),
        ctrl.sentInputs.takeLast(2),
    )
}
