package io.github.ankidesk.feature.session

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.RemoteTouchKind
import io.github.ankidesk.domain.session.RetryRemoteSessionUseCase
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import io.github.ankidesk.domain.session.TrackpadSensitivity
import io.github.ankidesk.ui.mvi.Store

private const val CENTER_COORD = 0.5f
private const val TAP_HOLD_ZERO = 0
private const val LONG_PRESS_MS = 650

enum class SessionInputMode {
    Direct,
    Trackpad,
}

data class SessionUiState(
    val remote: RemoteSessionState = RemoteSessionState(),
    val inputMode: SessionInputMode = SessionInputMode.Direct,
    val trackpadVisible: Boolean = true,
    val trackpadDragging: Boolean = false,
    val transform: ViewTransform = ViewTransform(),
    val toolbarExpanded: Boolean = true,
    val latencyVisible: Boolean = false,
    val textDialogVisible: Boolean = false,
    val videoGeometryRevision: Int = 0,
    val videoWidth: Int = 0,
    val videoHeight: Int = 0,
    val cursorX: Float = CENTER_COORD,
    val cursorY: Float = CENTER_COORD,
    val peerPlatform: DevicePlatform? = null,
    val scaleMode: DisplayScaleMode = DisplayScaleMode.Fit,
    val fullKeyboardVisible: Boolean = false,
)

sealed interface SessionIntent {
    sealed interface TrackpadAction : SessionIntent

    /** The gesture's DOWN revision; geometry and session replacement both invalidate it. */
    sealed interface GeometryOwnedInput : SessionIntent {
        val geometryRevision: Int
    }

    data class TrackpadInput(val action: TrackpadAction, val geometryRevision: Int) : SessionIntent

    data class ReleaseTouchInputs(override val geometryRevision: Int) : GeometryOwnedInput

    data object Start : SessionIntent

    data class SelectDisplay(val sessionId: String, val index: Int) : SessionIntent

    data class VideoSizeChanged(val width: Int, val height: Int, val display: Int? = null, val session: String? = null) : SessionIntent

    data class SetInputMode(val mode: SessionInputMode) : SessionIntent

    data class SetTrackpadVisible(val visible: Boolean) : SessionIntent

    data object ToggleTrackpadDrag : TrackpadAction

    data class SetTrackpadDragging(val dragging: Boolean) : TrackpadAction

    data class TrackpadScroll(val deltaX: Float, val deltaY: Float) : TrackpadAction

    data object ReleaseInputs : TrackpadAction

    data object Retry : SessionIntent

    data object ResetView : SessionIntent

    data class ClampView(val fit: VideoViewport, val width: Float, val height: Float, val bottomInset: Float = 0f) : SessionIntent

    data class EnsureCursorVisible(
        val fit: VideoViewport,
        val width: Float,
        val height: Float,
        val bottomInset: Float,
        val marginPx: Float = 24f,
    ) : SessionIntent

    data class SetScaleMode(val mode: DisplayScaleMode) : SessionIntent

    data class SetFullKeyboardVisible(val visible: Boolean) : SessionIntent

    data class TransformView(val transform: ViewTransform, val geometryRevision: Int? = null) : SessionIntent

    data class NativePinch(val scale: Float, val width: Float, val height: Float, val sessionId: String) : SessionIntent

    data class SetToolbarExpanded(val expanded: Boolean) : SessionIntent

    data object ToggleLatency : SessionIntent

    data class SetTextDialogVisible(val visible: Boolean) : SessionIntent

    data class PointerHover(val normX: Float, val normY: Float) : SessionIntent

    data class MouseButton(val button: RemoteMouseButton, val down: Boolean, val normX: Float, val normY: Float) : SessionIntent

    data class MouseWheel(val deltaX: Float, val deltaY: Float, val normX: Float, val normY: Float) : SessionIntent

    data class KeyHid(val usbHidUsage: Int, val down: Boolean, val sessionId: String? = null) : SessionIntent

    data class DirectTap(val normX: Float, val normY: Float, override val geometryRevision: Int) : GeometryOwnedInput

    data class DirectLongPress(val normX: Float, val normY: Float, override val geometryRevision: Int) : GeometryOwnedInput

    data class DirectSwipe(
        val startX: Float,
        val startY: Float,
        val endX: Float,
        val endY: Float,
        val durationMs: Int,
        override val geometryRevision: Int,
    ) : GeometryOwnedInput

    data class TrackpadMove(val deltaNormX: Float, val deltaNormY: Float) : TrackpadAction

    data object TrackpadPrimaryTap : TrackpadAction

    data object TrackpadSecondaryTap : TrackpadAction

    data class SendText(val text: String) : SessionIntent

    data class SystemAction(val action: RemoteSystemAction) : SessionIntent

    data object Disconnect : SessionIntent
}

internal data class SessionKeyboardStrokes(val strokes: List<SessionKeyStroke>, val sessionId: String?) : SessionIntent

internal data class SessionKeyboardChord(val modifiers: Set<Int>, val keys: List<SessionKeyStroke>, val sessionId: String) : SessionIntent

internal class SessionKeyboardCommit(val text: String, val sessionId: String, val preferText: Boolean = false) : SessionIntent

sealed interface SessionEffect {
    data object Closed : SessionEffect
}

class SessionStore(
    private val observeRemoteSession: ObserveRemoteSessionUseCase,
    private val sendRemoteInput: SendRemoteInputUseCase,
    private val disconnectRemoteSession: DisconnectRemoteSessionUseCase,
    defaultTrackpad: Boolean = false,
    scope: CoroutineScope,
    private val onInputModeChanged: (SessionInputMode) -> Unit = {},
    private val retryRemoteSession: RetryRemoteSessionUseCase? = null,
    trackpadSensitivity: Int = TrackpadSensitivity.DEFAULT_PERCENT,
    private val selectDisplay: suspend (String, Int) -> Unit = { _, _ -> },
    private val storeScope: CoroutineScope = CoroutineScope(scope.coroutineContext + SupervisorJob(scope.coroutineContext[Job])),
    initialScaleMode: DisplayScaleMode = DisplayScaleMode.Fit,
    private val onScaleModeChanged: (DisplayScaleMode) -> Unit = {},
) : Store<SessionUiState, SessionIntent, SessionEffect>(
        initialState =
            SessionUiState(
                inputMode = if (defaultTrackpad) SessionInputMode.Trackpad else SessionInputMode.Direct,
                scaleMode = initialScaleMode,
            ),
        scope = storeScope,
    ) {
    private val trackpadMovementScale = TrackpadSensitivity.multiplier(trackpadSensitivity)
    private var observerJob: Job? = null
    private val heldButtons = mutableSetOf<RemoteMouseButton>()
    private val heldKeys = mutableSetOf<Int>()

    /** Dispose UI ownership without disconnecting a possibly newer remote session. */
    fun close() {
        releaseInputs()
        observerJob?.cancel()
        storeScope.cancel()
    }

    override suspend fun handle(intent: SessionIntent) {
        if (state.value.remote.switchingDisplay) {
            when (intent) {
                SessionIntent.Start, SessionIntent.Disconnect, SessionIntent.Retry, SessionIntent.ReleaseInputs,
                is SessionIntent.SetToolbarExpanded, is SessionIntent.ClampView, is SessionIntent.SetFullKeyboardVisible -> Unit
                else -> return
            }
        }
        when (intent) {
            is SessionIntent.SelectDisplay -> {
                val remote = state.value.remote
                if (remote.sessionId == intent.sessionId && remote.phase == RemoteSessionPhase.Active &&
                    !remote.switchingDisplay && intent.index in 0 until remote.displayCount && intent.index != remote.selectedDisplay
                ) {
                    releaseInputs()
                    selectDisplay(intent.sessionId, intent.index)
                }
            }

            is SessionIntent.TrackpadInput -> {
                if (intent.geometryRevision == state.value.videoGeometryRevision) handleInput(intent.action)
            }

            is SessionIntent.GeometryOwnedInput -> {
                if (intent.geometryRevision == state.value.videoGeometryRevision) handleInput(intent)
            }

            SessionIntent.Start -> {
                startObserving()
            }

            is SessionIntent.VideoSizeChanged -> {
                val current = state.value.remote
                if ((intent.session == null || intent.session == current.sessionId) &&
                    (intent.display == null || intent.display == current.selectedDisplay)
                ) applyVideoGeometry(intent.width, intent.height)
            }

            is SessionIntent.KeyHid, is SessionKeyboardStrokes, is SessionKeyboardCommit, is SessionKeyboardChord -> {
                dispatchKeyboardInput(intent, state.value.remote, heldKeys, ::sendTracked)
            }

            SessionIntent.Disconnect -> {
                performDisconnect()
            }

            SessionIntent.Retry -> {
                if (state.value.remote.phase == RemoteSessionPhase.Failed && state.value.remote.retryAvailable) retryRemoteSession?.invoke()
            }

            else -> {
                handleInput(intent)
            }
        }
    }

    private fun handleView(intent: SessionIntent) {
        when (intent) {
            is SessionIntent.SetInputMode -> {
                if (intent.mode != state.value.inputMode) {
                    releaseInputs()
                    reduce { it.copy(inputMode = intent.mode, trackpadVisible = true) }
                    onInputModeChanged(intent.mode)
                }
            }

            is SessionIntent.SetTrackpadVisible -> {
                releaseInputs()
                reduce { it.copy(trackpadVisible = intent.visible) }
            }

            SessionIntent.ToggleTrackpadDrag -> {
                val down = !state.value.trackpadDragging
                sendTracked(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, down, state.value.cursorX, state.value.cursorY))
                reduce { it.copy(trackpadDragging = down) }
            }

            is SessionIntent.SetTrackpadDragging -> {
                if (intent.dragging != state.value.trackpadDragging) {
                    sendTracked(
                        RemoteInputCommand.MouseButton(RemoteMouseButton.Left, intent.dragging, state.value.cursorX, state.value.cursorY),
                    )
                    reduce { it.copy(trackpadDragging = intent.dragging) }
                }
            }

            is SessionIntent.TrackpadScroll -> {
                sendRemoteInput(RemoteInputCommand.MouseWheel(intent.deltaX, intent.deltaY, state.value.cursorX, state.value.cursorY))
            }

            SessionIntent.ReleaseInputs, is SessionIntent.ReleaseTouchInputs -> {
                releaseInputs()
            }

            SessionIntent.ResetView -> {
                reduce { it.copy(transform = ViewTransform()) }
            }

            is SessionIntent.ClampView -> {
                reduce { it.copy(transform = SessionViewTransform.clamp(it.transform, intent.fit, intent.width, intent.height, intent.bottomInset)) }
            }

            is SessionIntent.EnsureCursorVisible -> {
                reduce {
                    it.copy(
                        transform =
                            SessionViewTransform.ensurePointVisible(
                                it.transform,
                                intent.fit,
                                intent.width,
                                intent.height,
                                it.cursorY,
                                intent.bottomInset,
                                intent.marginPx,
                            ),
                    )
                }
            }

            is SessionIntent.SetScaleMode -> {
                onScaleModeChanged(intent.mode)
                reduce { it.copy(scaleMode = intent.mode, transform = ViewTransform()) }
            }

            is SessionIntent.SetFullKeyboardVisible -> {
                releaseInputs()
                reduce { it.copy(fullKeyboardVisible = intent.visible) }
            }

            is SessionIntent.NativePinch -> {
                val current = state.value
                if (current.remote.sessionId == intent.sessionId && current.remote.phase == RemoteSessionPhase.Active &&
                    intent.scale.isFinite() && intent.scale > 0f && intent.width > 0f && intent.height > 0f
                ) {
                    val fit =
                        SessionViewportMath.computeAspectFitViewport(
                            intent.width,
                            intent.height,
                            current.videoWidth,
                            current.videoHeight,
                        )
                    val next =
                        SessionViewTransform.gesture(
                            current.transform,
                            fit,
                            intent.width,
                            intent.height,
                            centroidX = intent.width / 2,
                            centroidY = intent.height / 2,
                            deltaX = 0f,
                            deltaY = 0f,
                            scale = intent.scale,
                        )
                    reduce { it.copy(transform = next) }
                }
            }

            is SessionIntent.TransformView -> {
                // An event already queued by a cancelled gesture must not restore the old view.
                if (intent.geometryRevision == null || intent.geometryRevision == state.value.videoGeometryRevision) {
                    reduce { it.copy(transform = intent.transform) }
                }
            }

            else -> {
                dispatchDirectInput(intent, ::sendTracked) { nx, ny -> reduce { it.copy(cursorX = nx, cursorY = ny) } }
            }
        }
    }

    private fun handleInput(intent: SessionIntent) {
        when (intent) {
            is SessionIntent.SetToolbarExpanded -> {
                reduce { it.copy(toolbarExpanded = intent.expanded, latencyVisible = intent.expanded && it.latencyVisible) }
            }

            SessionIntent.ToggleLatency -> {
                reduce { it.copy(latencyVisible = it.toolbarExpanded && !it.latencyVisible) }
            }

            is SessionIntent.SetTextDialogVisible -> {
                releaseInputs()
                reduce { it.copy(textDialogVisible = intent.visible) }
            }

            is SessionIntent.TrackpadMove -> {
                applyTrackpadMove(intent)
            }

            SessionIntent.TrackpadPrimaryTap -> {
                if (state.value.trackpadDragging) {
                    releaseInputs()
                } else {
                    sendRemoteInput.sendClick(RemoteMouseButton.Left, state.value.cursorX, state.value.cursorY)
                }
            }

            SessionIntent.TrackpadSecondaryTap -> {
                releaseInputs()
                sendRemoteInput.sendClick(RemoteMouseButton.Right, state.value.cursorX, state.value.cursorY)
            }

            is SessionIntent.SendText -> {
                if (intent.text.isNotEmpty()) sendRemoteInput(RemoteInputCommand.Text(intent.text))
                reduce { it.copy(textDialogVisible = false) }
            }

            else -> {
                handleView(intent)
            }
        }
    }

    private fun startObserving() {
        if (observerJob != null) return
        applyRemoteState(observeRemoteSession().value)
        observerJob =
            storeScope.launch {
                observeRemoteSession().collect { remote ->
                    applyRemoteState(remote)
                }
            }
    }

    private fun applyRemoteState(remote: RemoteSessionState) {
        val old = state.value.remote
        val newSession = old.sessionId != remote.sessionId || old.selectedDisplay != remote.selectedDisplay ||
            old.switchingDisplay != remote.switchingDisplay
        if (newSession || remote.phase != RemoteSessionPhase.Active) releaseInputs()
        if (newSession) {
            reduce {
                it.copy(
                    remote = remote,
                    latencyVisible = false,
                    textDialogVisible = false,
                    trackpadDragging = false,
                    videoWidth = remote.videoWidth,
                    videoHeight = remote.videoHeight,
                    videoGeometryRevision = it.videoGeometryRevision + 1,
                    cursorX = CENTER_COORD,
                    cursorY = CENTER_COORD,
                    transform = ViewTransform(),
                    trackpadVisible = true,
                )
            }
        } else {
            // Metadata updates can still carry a size older than the latest decoded frame.
            if (remote.videoWidth != old.videoWidth || remote.videoHeight != old.videoHeight) {
                applyVideoGeometry(remote.videoWidth, remote.videoHeight)
            }
            reduce { it.copy(remote = remote) }
        }
    }

    private fun applyVideoGeometry(width: Int, height: Int) {
        if (width <= 0 || height <= 0) return
        val current = state.value
        if (width == current.videoWidth && height == current.videoHeight) return
        releaseInputs()
        reduce {
            it.copy(
                videoWidth = width,
                videoHeight = height,
                videoGeometryRevision = it.videoGeometryRevision + 1,
                cursorX = CENTER_COORD,
                cursorY = CENTER_COORD,
                transform = ViewTransform(),
            )
        }
    }

    private fun applyTrackpadMove(intent: SessionIntent.TrackpadMove) {
        val nx = (state.value.cursorX + intent.deltaNormX * trackpadMovementScale).coerceIn(0f, 1f)
        val ny = (state.value.cursorY + intent.deltaNormY * trackpadMovementScale).coerceIn(0f, 1f)
        reduce { it.copy(cursorX = nx, cursorY = ny) }
        sendRemoteInput(RemoteInputCommand.MovePointer(nx, ny))
    }

    private fun sendTracked(command: RemoteInputCommand) {
        when (command) {
            is RemoteInputCommand.MouseButton -> if (command.down) heldButtons.add(command.button) else heldButtons.remove(command.button)
            is RemoteInputCommand.Key -> if (command.down) heldKeys.add(command.usbHidUsage) else heldKeys.remove(command.usbHidUsage)
            else -> Unit
        }
        sendRemoteInput(command)
    }

    private fun releaseInputs() {
        heldButtons.toList().forEach { sendTracked(RemoteInputCommand.MouseButton(it, false, state.value.cursorX, state.value.cursorY)) }
        heldKeys.toList().forEach { sendTracked(RemoteInputCommand.Key(it, false)) }
        reduce { it.copy(trackpadDragging = false) }
    }

    private suspend fun performDisconnect() {
        releaseInputs()
        observerJob?.cancel()
        observerJob = null
        disconnectRemoteSession()
        emit(SessionEffect.Closed)
    }
}

private fun RemoteSessionState.acceptsKeyboard(expectedSessionId: String?): Boolean =
    expectedSessionId != null && sessionId == expectedSessionId && phase == RemoteSessionPhase.Active && capabilities.keyboardInput

private inline fun dispatchKeyboardInput(
    intent: SessionIntent,
    remote: RemoteSessionState,
    heldKeys: Set<Int>,
    send: (RemoteInputCommand) -> Unit,
) {
    when (intent) {
        is SessionIntent.KeyHid -> {
            if (intent.sessionId == null || remote.acceptsKeyboard(intent.sessionId)) {
                send(RemoteInputCommand.Key(intent.usbHidUsage, intent.down))
            }
        }

        is SessionKeyboardStrokes -> {
            if (remote.acceptsKeyboard(intent.sessionId)) {
                intent.strokes.forEach { sendKeyStroke(it, heldKeys, send) }
            }
        }

        is SessionKeyboardChord -> {
            if (remote.acceptsKeyboard(intent.sessionId)) sendKeyboardChord(intent, heldKeys, send)
        }

        is SessionKeyboardCommit -> {
            if (remote.phase == RemoteSessionPhase.Active && remote.sessionId == intent.sessionId) {
                forwardKeyboardCommit(intent.text, remote.capabilities, heldKeys, intent.preferText, send)
            }
        }

        else -> {
            return
        }
    }
}

private inline fun sendKeyboardChord(intent: SessionKeyboardChord, heldKeys: Set<Int>, send: (RemoteInputCommand.Key) -> Unit) {
    val modifiers = intent.modifiers.filter { it in 0xE0..0xE3 }
    val owned = modifiers.filterNot(heldKeys::contains)
    val down = heldKeys + modifiers
    owned.forEach { send(RemoteInputCommand.Key(it, true)) }
    try {
        intent.keys.forEach { sendKeyStroke(it, down, send) }
    } finally {
        owned.asReversed().forEach { send(RemoteInputCommand.Key(it, false)) }
    }
}

private inline fun forwardKeyboardCommit(
    text: String,
    capabilities: PeerCapabilities,
    heldKeys: Set<Int>,
    preferText: Boolean,
    send: (RemoteInputCommand) -> Unit,
) {
    if (text.isEmpty() || text.length > MAX_KEYBOARD_COMMIT_LENGTH) return
    val controlStroke =
        if (capabilities.keyboardInput) {
            when (text) {
                "\n", "\r", "\r\n" -> SessionKeyStroke(HID_ENTER)
                "\t" -> SessionKeyStroke(HID_TAB)
                else -> null
            }
        } else {
            null
        }
    if (controlStroke != null) {
        sendKeyStroke(controlStroke, heldKeys, send)
        return
    }
    val useKeyStrokes = capabilities.keyboardInput && !(preferText && capabilities.textInput)
    val strokes = if (useKeyStrokes) sessionKeyStrokes(text) else null
    if (strokes != null) {
        strokes.forEach { sendKeyStroke(it, heldKeys, send) }
    } else if (capabilities.textInput) {
        send(RemoteInputCommand.Text(text))
    }
}

private inline fun sendKeyStroke(stroke: SessionKeyStroke, heldKeys: Set<Int>, send: (RemoteInputCommand.Key) -> Unit) {
    // Do not release a key or modifier the user is already holding on a physical keyboard.
    if (stroke.usage in heldKeys) return
    val addShift = stroke.shift && HID_LEFT_SHIFT !in heldKeys && HID_RIGHT_SHIFT !in heldKeys
    if (addShift) send(RemoteInputCommand.Key(HID_LEFT_SHIFT, true))
    send(RemoteInputCommand.Key(stroke.usage, true))
    send(RemoteInputCommand.Key(stroke.usage, false))
    if (addShift) send(RemoteInputCommand.Key(HID_LEFT_SHIFT, false))
}

private inline fun dispatchDirectInput(
    intent: SessionIntent,
    sendRemoteInput: (RemoteInputCommand) -> Unit,
    updateCursor: (Float, Float) -> Unit,
) {
    when (intent) {
        is SessionIntent.PointerHover -> {
            updateCursor(intent.normX, intent.normY)
            sendRemoteInput(RemoteInputCommand.MovePointer(intent.normX, intent.normY))
        }

        is SessionIntent.MouseButton -> {
            updateCursor(intent.normX, intent.normY)
            sendRemoteInput(RemoteInputCommand.MouseButton(intent.button, intent.down, intent.normX, intent.normY))
        }

        is SessionIntent.MouseWheel -> {
            updateCursor(intent.normX, intent.normY)
            sendRemoteInput(RemoteInputCommand.MouseWheel(intent.deltaX, intent.deltaY, intent.normX, intent.normY))
        }

        is SessionIntent.DirectTap -> {
            updateCursor(intent.normX, intent.normY)
            sendRemoteInput(
                RemoteInputCommand.TouchGesture(RemoteTouchKind.Tap, intent.normX, intent.normY, intent.normX, intent.normY, TAP_HOLD_ZERO),
            )
        }

        is SessionIntent.DirectLongPress -> {
            updateCursor(intent.normX, intent.normY)
            sendRemoteInput(
                RemoteInputCommand.TouchGesture(
                    RemoteTouchKind.LongPress,
                    intent.normX,
                    intent.normY,
                    intent.normX,
                    intent.normY,
                    LONG_PRESS_MS,
                ),
            )
        }

        is SessionIntent.DirectSwipe -> {
            updateCursor(intent.endX, intent.endY)
            sendRemoteInput(
                RemoteInputCommand.TouchGesture(
                    RemoteTouchKind.Swipe,
                    intent.startX,
                    intent.startY,
                    intent.endX,
                    intent.endY,
                    intent.durationMs,
                ),
            )
        }

        is SessionIntent.SystemAction -> {
            sendRemoteInput(RemoteInputCommand.SystemAction(intent.action))
        }

        else -> {}
    }
}

private fun SendRemoteInputUseCase.sendClick(button: RemoteMouseButton, x: Float, y: Float) {
    invoke(RemoteInputCommand.MouseButton(button, down = true, x, y))
    invoke(RemoteInputCommand.MouseButton(button, down = false, x, y))
}
