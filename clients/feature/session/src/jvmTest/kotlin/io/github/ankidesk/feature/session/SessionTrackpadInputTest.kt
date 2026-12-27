package io.github.ankidesk.feature.session

import kotlinx.coroutines.CoroutineScope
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
class SessionTrackpadInputTest {
    @Test
    fun decodedGeometryRejectsQueuedPadTapsMovesDragAndScroll() =
        runTest {
            val (ctrl, store) = trackpadSession(backgroundScope)
            runCurrent()
            val previousGeometry = store.state.value.videoGeometryRevision
            store.dispatch(SessionIntent.VideoSizeChanged(600, 800))
            runCurrent()
            val before = store.state.value
            val sentBefore = ctrl.sentInputs.toList()
            stalePadActions().forEach { store.dispatch(SessionIntent.TrackpadInput(it, previousGeometry)) }
            runCurrent()
            assertEquals(before, store.state.value)
            assertEquals(sentBefore, ctrl.sentInputs)
        }

    @Test
    fun observedGeometryRejectsQueuedPadTapsMovesDragAndScroll() =
        runTest {
            val (ctrl, store) = trackpadSession(backgroundScope)
            runCurrent()
            val previousGeometry = store.state.value.videoGeometryRevision
            ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 600, videoHeight = 800)
            runCurrent()
            val before = store.state.value
            val sentBefore = ctrl.sentInputs.toList()
            stalePadActions().forEach { store.dispatch(SessionIntent.TrackpadInput(it, previousGeometry)) }
            runCurrent()
            assertEquals(before, store.state.value)
            assertEquals(sentBefore, ctrl.sentInputs)
        }

    @Test
    fun cancelledOldPadCleanupCannotReleaseNewDragOrKey() =
        runTest {
            val (ctrl, store) = trackpadSession(backgroundScope)
            runCurrent()
            val previousGeometry = store.state.value.videoGeometryRevision
            store.dispatch(SessionIntent.VideoSizeChanged(600, 800))
            runCurrent()
            val currentGeometry = store.state.value.videoGeometryRevision
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.ToggleTrackpadDrag, currentGeometry))
            store.dispatch(SessionIntent.KeyHid(4, true))
            runCurrent()
            val heldState = store.state.value
            val heldInputs = ctrl.sentInputs.toList()
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.ReleaseInputs, previousGeometry))
            runCurrent()
            assertEquals(heldState, store.state.value)
            assertEquals(heldInputs, ctrl.sentInputs)
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.ReleaseInputs, currentGeometry))
            runCurrent()
            assertEquals(false, store.state.value.trackpadDragging)
            assertEquals(
                listOf(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, 0.5f, 0.5f), RemoteInputCommand.Key(4, false)),
                ctrl.sentInputs.takeLast(2),
            )
        }

    @Test
    fun currentGeometryStillDeliversPadMovementScrollAndClick() =
        runTest {
            val (ctrl, store) = trackpadSession(backgroundScope)
            runCurrent()
            val revision = store.state.value.videoGeometryRevision
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.TrackpadMove(0.1f, -0.1f), revision))
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.TrackpadScroll(1f, -2f), revision))
            store.dispatch(SessionIntent.TrackpadInput(SessionIntent.TrackpadPrimaryTap, revision))
            runCurrent()
            assertEquals(0.6f, store.state.value.cursorX)
            assertEquals(0.4f, store.state.value.cursorY)
            assertTrue(RemoteInputCommand.MouseWheel(1f, -2f, 0.6f, 0.4f) in ctrl.sentInputs)
            assertEquals(listOf(true, false), ctrl.sentInputs.filterIsInstance<RemoteInputCommand.MouseButton>().map { it.down })
        }
}

private fun stalePadActions(): List<SessionIntent.TrackpadAction> =
    listOf(
        SessionIntent.TrackpadPrimaryTap,
        SessionIntent.TrackpadSecondaryTap,
        SessionIntent.TrackpadMove(0.2f, -0.2f),
        SessionIntent.ToggleTrackpadDrag,
        SessionIntent.TrackpadScroll(1f, -2f),
    )

private fun trackpadSession(scope: CoroutineScope): Pair<RecordingRemoteController, SessionStore> {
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
    return ctrl to store
}
