package io.github.ankidesk.feature.session

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

internal class RecordingRemoteController : RemoteControlController {
    override val sessionState =
        MutableStateFlow(
            RemoteSessionState(
                sessionId = "s1",
                peerDeviceId = "d2",
                peerDeviceName = "Windows VM",
                phase = RemoteSessionPhase.Active,
                capabilities = PeerCapabilities(screenCapture = true, pointerInput = true, keyboardInput = true, systemActions = true),
            ),
        )
    val sentInputs = mutableListOf<RemoteInputCommand>()
    var retries = 0

    override suspend fun retry() {
        retries++
    }

    var disconnectedReason: String? = null

    override suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) = Unit

    override fun sendInput(command: RemoteInputCommand) {
        sentInputs += command
    }

    override suspend fun disconnect(reason: String) {
        disconnectedReason = reason
        sessionState.value = RemoteSessionState()
    }
}

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class SessionStoreTest {
    @Test
    fun shortcutReleasesItsOwnModifiersAndRejectsStaleSession() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.KeyHid(0xE0, true, "s1"))
            val keys = listOf(SessionKeyStroke(HID_A))
            store.dispatch(SessionKeyboardChord(setOf(0xE0, 0xE1), keys, "old"))
            store.dispatch(SessionKeyboardChord(setOf(0xE0, 0xE1), keys, "s1"))
            store.dispatch(SessionIntent.ReleaseInputs)
            runCurrent()
            assertEquals(
                listOf<RemoteInputCommand>(
                    RemoteInputCommand.Key(0xE0, true),
                    RemoteInputCommand.Key(0xE1, true),
                    RemoteInputCommand.Key(HID_A, true),
                    RemoteInputCommand.Key(HID_A, false),
                    RemoteInputCommand.Key(0xE1, false),
                    RemoteInputCommand.Key(0xE0, false),
                ),
                ctrl.sentInputs,
            )
        }

    @Test
    fun softKeyboardProducesKeyPairsAndPreservesAnAlreadyHeldModifier() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionKeyboardStrokes(assertNotNull(sessionKeyStrokes("aZ?0")), "s1"))
            store.dispatch(SessionIntent.KeyHid(HID_RIGHT_SHIFT, true, "s1"))
            store.dispatch(SessionKeyboardStrokes(assertNotNull(sessionKeyStrokes("!")), "s1"))
            store.dispatch(SessionIntent.ReleaseInputs)
            runCurrent()
            assertEquals(
                listOf<RemoteInputCommand>(
                    RemoteInputCommand.Key(0x04, true),
                    RemoteInputCommand.Key(0x04, false),
                    RemoteInputCommand.Key(HID_LEFT_SHIFT, true),
                    RemoteInputCommand.Key(0x1D, true),
                    RemoteInputCommand.Key(0x1D, false),
                    RemoteInputCommand.Key(HID_LEFT_SHIFT, false),
                    RemoteInputCommand.Key(HID_LEFT_SHIFT, true),
                    RemoteInputCommand.Key(0x38, true),
                    RemoteInputCommand.Key(0x38, false),
                    RemoteInputCommand.Key(HID_LEFT_SHIFT, false),
                    RemoteInputCommand.Key(0x27, true),
                    RemoteInputCommand.Key(0x27, false),
                    RemoteInputCommand.Key(HID_RIGHT_SHIFT, true),
                    RemoteInputCommand.Key(0x1E, true),
                    RemoteInputCommand.Key(0x1E, false),
                    RemoteInputCommand.Key(HID_RIGHT_SHIFT, false),
                ),
                ctrl.sentInputs,
            )
            assertNull(sessionKeyStrokes("abc中文"))
        }

    @Test
    fun keyboardCallbacksCannotSendToTheWrongOrUnsupportedSession() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            val strokes = assertNotNull(sessionKeyStrokes("x"))
            store.dispatch(SessionIntent.KeyHid(0x1B, true, "old-session"))
            store.dispatch(SessionKeyboardStrokes(strokes, "old-session"))
            runCurrent()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(capabilities = PeerCapabilities())
            runCurrent()
            store.dispatch(SessionKeyboardStrokes(strokes, "s1"))
            runCurrent()
            assertTrue(ctrl.sentInputs.isEmpty())
        }

    @Test
    fun committedChinesePreservesTextAndAsciiStillSendsKeyEvents() =
        runTest {
            val ctrl = RecordingRemoteController()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(capabilities = PeerCapabilities(keyboardInput = true, textInput = true))
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionKeyboardCommit("a", "s1"))
            store.dispatch(SessionKeyboardCommit("中文，😀", "s1"))
            store.dispatch(SessionKeyboardCommit("English and 中文", "s1", preferText = true))
            store.dispatch(SessionKeyboardCommit("旧会话", "previous", preferText = true))
            runCurrent()
            assertEquals(
                listOf<RemoteInputCommand>(
                    RemoteInputCommand.Key(4, true),
                    RemoteInputCommand.Key(4, false),
                    RemoteInputCommand.Text("中文，😀"),
                    RemoteInputCommand.Text("English and 中文"),
                ),
                ctrl.sentInputs,
            )
        }

    @Test
    fun enterAndTabUsePhysicalKeysEvenWhenPreferTextIsEnabled() =
        runTest {
            val ctrl = RecordingRemoteController()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(capabilities = PeerCapabilities(keyboardInput = true, textInput = true))
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionKeyboardCommit("\n", "s1", preferText = true))
            store.dispatch(SessionKeyboardCommit("\r\n", "s1", preferText = true))
            store.dispatch(SessionKeyboardCommit("\t", "s1", preferText = true))
            store.dispatch(SessionKeyboardCommit("English and 中文", "s1", preferText = true))
            runCurrent()
            assertEquals(
                listOf<RemoteInputCommand>(
                    RemoteInputCommand.Key(HID_ENTER, true),
                    RemoteInputCommand.Key(HID_ENTER, false),
                    RemoteInputCommand.Key(HID_ENTER, true),
                    RemoteInputCommand.Key(HID_ENTER, false),
                    RemoteInputCommand.Key(HID_TAB, true),
                    RemoteInputCommand.Key(HID_TAB, false),
                    RemoteInputCommand.Text("English and 中文"),
                ),
                ctrl.sentInputs,
            )
        }

    @Test
    fun ensureCursorVisibleShiftsPanUpAndClampZeroRestoresIt() =
        runTest {
            val ctrl = RecordingRemoteController()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 1920, videoHeight = 1080)
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            val width = 817f
            val height = 375f
            val fit = SessionViewportMath.computeAspectFitViewport(width, height, 1920, 1080)
            store.dispatch(SessionIntent.PointerHover(0.5f, 0.88f))
            store.dispatch(SessionIntent.EnsureCursorVisible(fit, width, height, bottomInset = 200f, marginPx = 24f))
            runCurrent()
            assertTrue(store.state.value.transform.panY < -100f, "Expected upward panY above bottom inset")
            store.dispatch(SessionIntent.ClampView(fit, width, height, bottomInset = 0f))
            runCurrent()
            assertEquals(0f, store.state.value.transform.panY, 0.001f)
        }

    @Test
    fun trackpadSensitivityScalesMovementWithoutChangingScroll() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    defaultTrackpad = true,
                    trackpadSensitivity = 200,
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.TrackpadMove(0.125f, -0.125f))
            store.dispatch(SessionIntent.TrackpadScroll(2f, -4f))
            runCurrent()
            assertEquals(
                listOf<RemoteInputCommand>(
                    RemoteInputCommand.MovePointer(0.75f, 0.25f),
                    RemoteInputCommand.MouseWheel(2f, -4f, 0.75f, 0.25f),
                ),
                ctrl.sentInputs,
            )
        }

    @Test
    fun switchingInputModeReleasesHeldButtonsAndKeys() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.MouseButton(RemoteMouseButton.Left, true, 0.3f, 0.4f))
            store.dispatch(SessionIntent.KeyHid(0x04, true))
            store.dispatch(SessionIntent.SetInputMode(SessionInputMode.Trackpad))
            runCurrent()
            assertEquals(
                RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, 0.3f, 0.4f),
                ctrl.sentInputs.filterIsInstance<RemoteInputCommand.MouseButton>().last(),
            )
            assertEquals(RemoteInputCommand.Key(0x04, false), ctrl.sentInputs.filterIsInstance<RemoteInputCommand.Key>().last())
        }

    @Test
    fun newSessionClearsOldVideoGeometryAndCursor() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.VideoSizeChanged(1920, 1080))
            store.dispatch(SessionIntent.PointerHover(0.2f, 0.8f))
            runCurrent()
            ctrl.sessionState.value = ctrl.sessionState.value.copy(sessionId = "s2", videoWidth = 800, videoHeight = 600)
            runCurrent()
            assertEquals(800, store.state.value.videoWidth)
            assertEquals(600, store.state.value.videoHeight)
            assertEquals(0.5f, store.state.value.cursorX)
            assertEquals(0.5f, store.state.value.cursorY)
        }

    @Test
    fun trackpadDragScrollHideAndPreferenceChoiceWork() =
        runTest {
            val ctrl = RecordingRemoteController()
            val choices = mutableListOf<SessionInputMode>()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    defaultTrackpad = true,
                    scope = backgroundScope,
                    onInputModeChanged = choices::add,
                )
            assertEquals(SessionInputMode.Trackpad, store.state.value.inputMode)
            store.dispatch(SessionIntent.ToggleTrackpadDrag)
            store.dispatch(SessionIntent.TrackpadMove(2f, -2f))
            store.dispatch(SessionIntent.TrackpadScroll(1f, -3f))
            store.dispatch(SessionIntent.SetTrackpadVisible(false))
            store.dispatch(SessionIntent.SetInputMode(SessionInputMode.Direct))
            runCurrent()
            assertEquals(listOf(SessionInputMode.Direct), choices)
            assertEquals(1f, store.state.value.cursorX)
            assertEquals(0f, store.state.value.cursorY)
            assertEquals(listOf(true, false), ctrl.sentInputs.filterIsInstance<RemoteInputCommand.MouseButton>().map { it.down })
            assertEquals(
                RemoteInputCommand.MouseWheel(1f, -3f, 1f, 0f),
                ctrl.sentInputs.filterIsInstance<RemoteInputCommand.MouseWheel>().single(),
            )
        }

    @Test
    fun unavailableRetryDoesNotRetryAndCancelClosesRecovery() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                    retryRemoteSession =
                        io.github.ankidesk.domain.session
                            .RetryRemoteSessionUseCase(ctrl),
                )
            ctrl.sessionState.value = ctrl.sessionState.value.copy(phase = RemoteSessionPhase.Failed, retryAvailable = false)
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.Retry)
            runCurrent()
            assertEquals(0, ctrl.retries)
            ctrl.sessionState.value = ctrl.sessionState.value.copy(retryAvailable = true)
            runCurrent()
            store.dispatch(SessionIntent.Retry)
            runCurrent()
            assertEquals(1, ctrl.retries)
            ctrl.sessionState.value =
                ctrl.sessionState.value.copy(phase = RemoteSessionPhase.Reconnecting, reconnectSecondsRemaining = 24, reconnectAttempt = 2)
            runCurrent()
            assertEquals(24, store.state.value.remote.reconnectSecondsRemaining)
            store.dispatch(SessionIntent.Disconnect)
            runCurrent()
            assertEquals("user_disconnect", ctrl.disconnectedReason)
        }

    @Test
    fun videoResolutionChangeResetsZoomAndTappingEndsLatchedDrag() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    defaultTrackpad = true,
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.TransformView(ViewTransform(3f, 20f, 40f)))
            store.dispatch(SessionIntent.ToggleTrackpadDrag)
            store.dispatch(SessionIntent.TrackpadPrimaryTap)
            runCurrent()
            assertEquals(false, store.state.value.trackpadDragging)
            ctrl.sessionState.value = ctrl.sessionState.value.copy(videoWidth = 600, videoHeight = 800)
            runCurrent()
            assertEquals(ViewTransform(), store.state.value.transform)
        }

    @Test
    fun disposalReleasesHeldInputAndStopsObservingWithoutDisconnectingReplacement() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.MouseButton(RemoteMouseButton.Left, true, 0.2f, 0.4f))
            runCurrent()
            store.close()
            val closedState = store.state.value
            ctrl.sessionState.value = ctrl.sessionState.value.copy(sessionId = "replacement")
            store.dispatch(SessionIntent.KeyHid(4, true))
            runCurrent()
            assertEquals(closedState, store.state.value)
            assertEquals(
                false,
                ctrl.sentInputs
                    .filterIsInstance<RemoteInputCommand.MouseButton>()
                    .last()
                    .down,
            )
            assertEquals(0, ctrl.sentInputs.filterIsInstance<RemoteInputCommand.Key>().size)
            assertNull(ctrl.disconnectedReason)
        }

    @Test
    fun directInputCarriesTheCursorIntoTrackpadMode() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    ObserveRemoteSessionUseCase(ctrl),
                    SendRemoteInputUseCase(ctrl),
                    DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )
            store.dispatch(SessionIntent.DirectTap(0.2f, 0.8f, store.state.value.videoGeometryRevision))
            runCurrent()
            assertEquals(0.2f, store.state.value.cursorX)
            assertEquals(0.8f, store.state.value.cursorY)
            store.dispatch(SessionIntent.DirectSwipe(0.2f, 0.8f, 0.4f, 0.6f, 180, store.state.value.videoGeometryRevision))
            store.dispatch(SessionIntent.SetInputMode(SessionInputMode.Trackpad))
            runCurrent()
            assertEquals(0.4f, store.state.value.cursorX)
            assertEquals(0.6f, store.state.value.cursorY)
        }

    @Test
    fun aspectFitViewportMapsLetterboxedCoordinatesAccurately() {
        val vp = SessionViewportMath.computeAspectFitViewport(1000f, 1000f, 1600, 800)
        assertEquals(0f, vp.left)
        assertEquals(250f, vp.top)
        assertEquals(1000f, vp.width)
        assertEquals(500f, vp.height)

        assertNull(SessionViewportMath.toNormalized(500f, 100f, vp, clampInside = false))
        val center = SessionViewportMath.toNormalized(500f, 500f, vp, clampInside = false)
        assertNotNull(center)
        assertEquals(0.5f, center.x)
        assertEquals(0.5f, center.y)
    }

    @Test
    fun directTrackpadKeyboardAndDisconnectWork() =
        runTest {
            val ctrl = RecordingRemoteController()
            val store =
                SessionStore(
                    observeRemoteSession = ObserveRemoteSessionUseCase(ctrl),
                    sendRemoteInput = SendRemoteInputUseCase(ctrl),
                    disconnectRemoteSession = DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                )

            store.dispatch(SessionIntent.Start)
            runCurrent()
            store.dispatch(SessionIntent.DirectTap(0.25f, 0.75f, store.state.value.videoGeometryRevision))
            store.dispatch(SessionIntent.SetInputMode(SessionInputMode.Trackpad))
            store.dispatch(SessionIntent.TrackpadMove(0.1f, -0.2f))
            store.dispatch(SessionIntent.TrackpadSecondaryTap)
            store.dispatch(SessionIntent.KeyHid(0x04, down = true))
            store.dispatch(SessionIntent.SendText("AnkiDesk"))
            store.dispatch(SessionIntent.SystemAction(RemoteSystemAction.Home))
            store.dispatch(SessionIntent.SystemAction(RemoteSystemAction.CtrlAltDel))

            val state = store.state.first { it.inputMode == SessionInputMode.Trackpad && it.cursorX > 0.3f }
            assertEquals(0.35f, state.cursorX, 0.01f)
            assertEquals(0.55f, state.cursorY, 0.01f)

            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.TouchGesture })
            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.MouseButton && it.button == RemoteMouseButton.Right && it.down })
            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.Key && it.usbHidUsage == 0x04 && it.down })
            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.Text && it.text == "AnkiDesk" })
            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.SystemAction && it.action == RemoteSystemAction.Home })
            assertTrue(ctrl.sentInputs.any { it is RemoteInputCommand.SystemAction && it.action == RemoteSystemAction.CtrlAltDel })

            store.dispatch(SessionIntent.Disconnect)
            assertEquals(SessionEffect.Closed, store.effects.first())
            assertEquals("user_disconnect", ctrl.disconnectedReason)
        }

    @Test
    fun displayScaleModeAndClampViewPreserveZoomAcrossResize() =
        runTest {
            val ctrl = RecordingRemoteController()
            var savedMode: DisplayScaleMode? = null
            val store =
                SessionStore(
                    observeRemoteSession = ObserveRemoteSessionUseCase(ctrl),
                    sendRemoteInput = SendRemoteInputUseCase(ctrl),
                    disconnectRemoteSession = DisconnectRemoteSessionUseCase(ctrl),
                    scope = backgroundScope,
                    initialScaleMode = DisplayScaleMode.Fit,
                    onScaleModeChanged = { savedMode = it },
                )
            store.dispatch(SessionIntent.Start)
            runCurrent()

            val fit = SessionViewportMath.computeViewport(1000f, 1000f, 1920, 1080, DisplayScaleMode.Fit)
            val fill = SessionViewportMath.computeViewport(1000f, 1000f, 1920, 1080, DisplayScaleMode.Fill)
            val oneToOne = SessionViewportMath.computeViewport(1000f, 1000f, 1920, 1080, DisplayScaleMode.OneToOne)
            assertEquals(1000f, fit.width, 0.01f)
            assertEquals(1000f, fill.height, 0.01f)
            assertTrue(fill.width > 1000f)
            assertEquals(1920f, oneToOne.width, 0.01f)
            assertEquals(1080f, oneToOne.height, 0.01f)

            store.dispatch(SessionIntent.TransformView(ViewTransform(zoom = 2.5f, panX = 180f, panY = 90f)))
            runCurrent()
            val unfoldedFit = SessionViewportMath.computeViewport(1600f, 1200f, 1920, 1080, DisplayScaleMode.Fit)
            store.dispatch(SessionIntent.ClampView(unfoldedFit, 1600f, 1200f))
            runCurrent()
            assertEquals(2.5f, store.state.value.transform.zoom, 0.001f)

            store.dispatch(SessionIntent.SetScaleMode(DisplayScaleMode.Fill))
            runCurrent()
            assertEquals(DisplayScaleMode.Fill, store.state.value.scaleMode)
            assertEquals(DisplayScaleMode.Fill, savedMode)
            assertEquals(ViewTransform(), store.state.value.transform)
        }
}
