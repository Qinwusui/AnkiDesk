package io.github.ankidesk.feature.session

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme
import io.github.ankidesk.webrtc.RemoteVideoSink
import io.github.ankidesk.webrtc.VideoSurface
import kotlin.math.roundToInt

private const val TOOLBAR_AUTO_HIDE_MS = 8_000L
private const val MAX_KEYBOARD_INSET_FRACTION = 0.85f
private const val COMPACT_LANDSCAPE_HEIGHT_DP = 520

// Native shells may supply the collapsed handle while retaining Android's menu and input semantics.
val LocalSessionOverlay = androidx.compose.runtime.staticCompositionLocalOf<((Boolean, ((SessionIntent) -> Unit)?) -> Unit)?> { null }

@Composable
fun SessionScreen(
    store: SessionStore,
    videoSink: RemoteVideoSink?,
    isZh: Boolean,
    modifier: Modifier = Modifier,
    canRememberPassword: Boolean = false,
    onRetryPassword: ((String, Boolean, ConnectionPasswordKind) -> Unit)? = null,
    nativePinches: Flow<Float>? = null,
    peerPlatform: DevicePlatform? = null,
    exchange: (@Composable () -> Unit)? = null,
    exchangeAlert: Boolean = false,
    useFloatingBall: Boolean = false,
    onQualityPresetSelected: ((VideoQualityPreset) -> Unit)? = null,
    autoClipboard: Boolean? = null,
    onToggleAutoClipboard: ((Boolean) -> Unit)? = null,
    orientationLock: String? = null,
    onOrientationLockChanged: ((String) -> Unit)? = null,
    pointerCaptureEnabled: Boolean = false,
    onTogglePointerCapture: ((Boolean) -> Unit)? = null,
    bindPointerCaptureDispatcher: (((SessionIntent) -> Unit)?) -> Unit = {},
    backMenuToggleTick: Int = 0,
) {
    val state by store.state.collectAsState()
    val strings = sessionStrings(isZh)
    val overlay = LocalSessionOverlay.current
    val showHandle = state.remote.phase == RemoteSessionPhase.Active && !state.toolbarExpanded
    LaunchedEffect(store, showHandle) { overlay?.invoke(showHandle, store::dispatch) }
    val windowFocused = LocalWindowInfo.current.isWindowFocused
    LaunchedEffect(store) { store.dispatch(SessionIntent.Start) }
    LaunchedEffect(windowFocused) { if (!windowFocused) store.dispatch(SessionIntent.ReleaseInputs) }
    LaunchedEffect(backMenuToggleTick) {
        if (backMenuToggleTick > 0) {
            store.dispatch(SessionIntent.SetToolbarExpanded(!store.state.value.toolbarExpanded))
        }
    }
    DisposableEffect(store) {
        bindPointerCaptureDispatcher(store::dispatch)
        onDispose {
            overlay?.invoke(false, null)
            bindPointerCaptureDispatcher(null)
            store.dispatch(SessionIntent.ReleaseInputs)
        }
    }
    Box(modifier.fillMaxSize().background(Color.Black), contentAlignment = Alignment.Center) {
        if (state.remote.phase != RemoteSessionPhase.Active) {
            SessionStatusCard(state, strings, store::dispatch, canRememberPassword, onRetryPassword)
        } else {
            ActiveSessionViewport(
                state.copy(peerPlatform = peerPlatform),
                videoSink,
                strings,
                store::dispatch,
                nativePinches,
                exchange,
                exchangeAlert,
                useFloatingBall,
                onQualityPresetSelected,
                autoClipboard,
                onToggleAutoClipboard,
                orientationLock,
                onOrientationLockChanged,
                pointerCaptureEnabled,
                onTogglePointerCapture,
            )
        }
    }
}

@Composable
private fun ActiveSessionViewport(
    state: SessionUiState,
    videoSink: RemoteVideoSink?,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    nativePinches: Flow<Float>?,
    exchange: (@Composable () -> Unit)?,
    exchangeAlert: Boolean,
    useFloatingBall: Boolean,
    onQualityPresetSelected: ((VideoQualityPreset) -> Unit)?,
    autoClipboard: Boolean?,
    onToggleAutoClipboard: ((Boolean) -> Unit)?,
    orientationLock: String?,
    onOrientationLockChanged: ((String) -> Unit)?,
    pointerCaptureEnabled: Boolean,
    onTogglePointerCapture: ((Boolean) -> Unit)?,
) {
    var rootSize by remember { mutableStateOf(IntSize.Zero) }
    var size by remember { mutableStateOf(IntSize.Zero) }
    val density = LocalDensity.current
    val focus = remember { FocusRequester() }
    val compactLandscape = with(density) { rootSize.width > rootSize.height && rootSize.height.toDp() < COMPACT_LANDSCAPE_HEIGHT_DP.dp }
    val keyboard =
        key(state.remote.sessionId, state.remote.selectedDisplay, state.remote.switchingDisplay) {
            sessionKeyboard(
                state = state,
                strings = strings,
                onIntent = onIntent,
                restoreViewportFocus = { focus.requestFocus() },
                compactLandscape = compactLandscape,
                onSwitchToFullKeyboard = { onIntent(SessionIntent.SetFullKeyboardVisible(true)) },
            )
        }
    val keyboardOpen = keyboard?.selected == true
    val extrasStrip = keyboard?.extras
    var imeAccessoryHeightPx by remember { mutableIntStateOf(0) }
    var virtualKeyboardHeightPx by remember { mutableIntStateOf(0) }
    val imeBottomPx = WindowInsets.ime.getBottom(density).toFloat()
    val barDockedBelowViewport = compactLandscape && extrasStrip != null && imeBottomPx == 0f
    LaunchedEffect(extrasStrip != null, barDockedBelowViewport) {
        if (extrasStrip == null || barDockedBelowViewport) imeAccessoryHeightPx = 0
    }
    val bottomInsetPx =
        when {
            barDockedBelowViewport -> {
                0f
            }

            keyboardOpen && imeBottomPx > 0f -> {
                val accessory = if (extrasStrip != null) imeAccessoryHeightPx else 0
                (imeBottomPx + accessory).coerceAtMost(size.height * MAX_KEYBOARD_INSET_FRACTION)
            }

            state.fullKeyboardVisible && !keyboardOpen -> {
                virtualKeyboardHeightPx.toFloat().coerceAtMost(size.height * MAX_KEYBOARD_INSET_FRACTION)
            }

            else -> {
                0f
            }
        }
    val fit =
        SessionViewportMath.computeViewport(
            size.width.toFloat(),
            size.height.toFloat(),
            state.videoWidth,
            state.videoHeight,
            state.scaleMode,
        )
    val painted = SessionViewTransform.painted(fit, state.transform, size.width.toFloat(), size.height.toFloat())
    val latestState by rememberUpdatedState(state)
    val geometry by rememberUpdatedState(ViewportGeometry(fit, painted, size, bottomInsetPx))
    val pinchSession = state.remote.sessionId
    LaunchedEffect(nativePinches, pinchSession) {
        if (pinchSession != null) {
            nativePinches?.collect { scale ->
                if (!latestState.textDialogVisible) {
                    onIntent(SessionIntent.NativePinch(scale, size.width.toFloat(), size.height.toFloat(), pinchSession))
                }
            }
        }
    }
    LaunchedEffect(state.remote.sessionId, state.remote.selectedDisplay) { onIntent(SessionIntent.ResetView) }
    LaunchedEffect(size, state.scaleMode) {
        if (size.width > 0 && size.height > 0) {
            onIntent(SessionIntent.ClampView(fit, size.width.toFloat(), size.height.toFloat(), bottomInsetPx))
        }
    }
    var preKeyboardTransform by remember(state.remote.sessionId, state.remote.selectedDisplay) { mutableStateOf<ViewTransform?>(null) }
    var prevBottomInset by remember(state.remote.sessionId, state.remote.selectedDisplay) { mutableFloatStateOf(0f) }
    LaunchedEffect(bottomInsetPx, state.cursorY, size, state.scaleMode) {
        if (size.width <= 0 || size.height <= 0) return@LaunchedEffect
        val wasOpen = prevBottomInset > 0f
        val isOpen = bottomInsetPx > 0f
        prevBottomInset = bottomInsetPx
        if (!wasOpen && isOpen) {
            preKeyboardTransform = latestState.transform
            onIntent(
                SessionIntent.EnsureCursorVisible(
                    fit,
                    size.width.toFloat(),
                    size.height.toFloat(),
                    bottomInsetPx,
                    with(density) { 28.dp.toPx() },
                ),
            )
        } else if (wasOpen && !isOpen) {
            val saved = preKeyboardTransform
            preKeyboardTransform = null
            if (saved != null) {
                val restored = SessionViewTransform.clamp(saved, fit, size.width.toFloat(), size.height.toFloat(), 0f)
                onIntent(SessionIntent.TransformView(restored, latestState.videoGeometryRevision))
            } else {
                onIntent(SessionIntent.ClampView(fit, size.width.toFloat(), size.height.toFloat(), 0f))
            }
        } else if (isOpen) {
            onIntent(
                SessionIntent.EnsureCursorVisible(
                    fit,
                    size.width.toFloat(),
                    size.height.toFloat(),
                    bottomInsetPx,
                    with(density) { 28.dp.toPx() },
                ),
            )
        }
    }
    val acceptsKeys = LocalWindowInfo.current.isWindowFocused && !state.textDialogVisible && !state.remote.switchingDisplay && !keyboardOpen
    val keyboardEnabled by rememberUpdatedState(acceptsKeys)
    LaunchedEffect(acceptsKeys, state.remote.sessionId) {
        if (acceptsKeys) focus.requestFocus()
    }
    Column(Modifier.fillMaxSize().onSizeChanged { rootSize = it }) {
        Box(
            Modifier
                .weight(1f)
                .fillMaxWidth()
                .clipToBounds()
                .onSizeChanged { size = it },
        ) {
            key(state.remote.sessionId, state.remote.selectedDisplay, videoSink) {
                SessionVideoImage(state, videoSink.takeUnless { state.remote.switchingDisplay }, strings, onIntent)
            }
            key(state.remote.sessionId, state.remote.selectedDisplay, state.remote.switchingDisplay) {
                SessionViewportKeyboard(focus, state, acceptsKeys, onIntent)
            }
            val interactionModifier =
                Modifier
                    .fillMaxSize()
                    .remoteMouseInput(
                        Triple(state.remote.sessionId, state.remote.selectedDisplay, state.remote.switchingDisplay),
                        { geometry },
                        { if (keyboardEnabled) focus.requestFocus() },
                        onIntent,
                    )
            Box(
                if (state.inputMode == SessionInputMode.Direct) {
                    interactionModifier.remoteTouchInput(
                        state.inputMode,
                        Triple(state.remote.sessionId, size, state.videoGeometryRevision),
                        { geometry },
                        { latestState },
                        onIntent,
                    )
                } else {
                    interactionModifier
                },
            )
            if (state.inputMode == SessionInputMode.Trackpad) {
                SessionTrackpad(state, strings, onIntent, Modifier.fillMaxSize(), geometry = { geometry })
            }
            if ((state.inputMode == SessionInputMode.Trackpad || state.remote.capabilities.touchInput) && painted.width > 0f) {
                VirtualCursorArrow(state, painted)
            }
            SessionOverlays(
                state = state,
                strings = strings,
                onIntent = onIntent,
                focus = focus,
                keyboard = keyboard,
                compactLandscape = compactLandscape,
                renderExtrasOverlay = !barDockedBelowViewport,
                bottomInsetPx = bottomInsetPx,
                onImeAccessoryHeightChanged = { imeAccessoryHeightPx = it },
                onVirtualKeyboardHeightChanged = { virtualKeyboardHeightPx = it },
                exchange = exchange,
                exchangeAlert = exchangeAlert,
                useFloatingBall = useFloatingBall,
                onQualityPresetSelected = onQualityPresetSelected,
                autoClipboard = autoClipboard,
                onToggleAutoClipboard = onToggleAutoClipboard,
                orientationLock = orientationLock,
                onOrientationLockChanged = onOrientationLockChanged,
                pointerCaptureEnabled = pointerCaptureEnabled,
                onTogglePointerCapture = onTogglePointerCapture,
            )
        }
        if (barDockedBelowViewport) {
            FlushLandscapeAccessoryBar(extrasStrip)
        }
    }
}

@Composable
private fun FlushLandscapeAccessoryBar(strip: @Composable () -> Unit, modifier: Modifier = Modifier) {
    Box(
        modifier
            .fillMaxWidth()
            .background(AnkiTheme.colors.surface)
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    down.consume()
                    do {
                        val event = awaitPointerEvent()
                        event.changes.forEach { it.consume() }
                    } while (event.changes.any { it.pressed })
                }
            },
    ) {
        Box(
            Modifier
                .fillMaxWidth()
                .height(1.dp)
                .background(AnkiTheme.colors.borderStrong)
                .align(Alignment.TopCenter),
        )
        Box(
            Modifier
                .fillMaxWidth()
                .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal))
                .padding(horizontal = 6.dp, vertical = 3.dp),
        ) { strip() }
    }
}

@Composable
private fun BoxScope.SessionOverlays(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    focus: FocusRequester,
    keyboard: SessionKeyboardButton?,
    compactLandscape: Boolean,
    renderExtrasOverlay: Boolean,
    bottomInsetPx: Float,
    onImeAccessoryHeightChanged: (Int) -> Unit,
    onVirtualKeyboardHeightChanged: (Int) -> Unit,
    exchange: (@Composable () -> Unit)?,
    exchangeAlert: Boolean,
    useFloatingBall: Boolean,
    onQualityPresetSelected: ((VideoQualityPreset) -> Unit)?,
    autoClipboard: Boolean?,
    onToggleAutoClipboard: ((Boolean) -> Unit)?,
    orientationLock: String?,
    onOrientationLockChanged: ((String) -> Unit)?,
    pointerCaptureEnabled: Boolean,
    onTogglePointerCapture: ((Boolean) -> Unit)?,
) {
    val keyboardOpen = keyboard?.selected == true
    val extrasStrip = keyboard?.extras
    LaunchedEffect(state.fullKeyboardVisible, keyboardOpen) {
        if (!state.fullKeyboardVisible || keyboardOpen) onVirtualKeyboardHeightChanged(0)
    }
    if (renderExtrasOverlay && extrasStrip != null) {
        if (compactLandscape) {
            FlushLandscapeAccessoryBar(
                strip = extrasStrip,
                modifier =
                    Modifier
                        .align(Alignment.BottomCenter)
                        .windowInsetsPadding(WindowInsets.ime)
                        .onSizeChanged { onImeAccessoryHeightChanged(it.height) },
            )
        } else {
            Box(
                Modifier
                    .align(Alignment.BottomCenter)
                    .windowInsetsPadding(WindowInsets.safeDrawing.union(WindowInsets.ime))
                    .padding(6.dp)
                    .onSizeChanged { onImeAccessoryHeightChanged(it.height) },
            ) {
                SessionSurface(Modifier.widthIn(max = 820.dp)) { extrasStrip() }
            }
        }
    }
    if (state.fullKeyboardVisible && !keyboardOpen) {
        val switchToIme: (() -> Unit)? =
            keyboard?.takeIf { !it.selected }?.let { kb ->
                {
                    onIntent(SessionIntent.SetFullKeyboardVisible(false))
                    kb.onClick()
                }
            }
        SessionVirtualKeyboard(
            state = state,
            strings = strings,
            onIntent = onIntent,
            onClose = {
                onIntent(SessionIntent.SetFullKeyboardVisible(false))
                focus.requestFocus()
            },
            modifier = Modifier.align(Alignment.BottomCenter).onSizeChanged { onVirtualKeyboardHeightChanged(it.height) },
            compactLandscape = compactLandscape,
            onSwitchToIme = switchToIme,
        )
    }
    LaunchedEffect(keyboardOpen) { if (keyboardOpen) onIntent(SessionIntent.ReleaseInputs) }
    val keepToolbarOpen =
        state.remote.switchingDisplay || exchangeAlert || state.textDialogVisible || keyboardOpen || state.latencyVisible || useFloatingBall
    LaunchedEffect(state.toolbarExpanded, keepToolbarOpen) {
        if (state.toolbarExpanded && !keepToolbarOpen) {
            delay(TOOLBAR_AUTO_HIDE_MS)
            onIntent(SessionIntent.SetToolbarExpanded(false))
        }
    }
    if (state.remote.pointerInputBlocked) {
        AnkiText(
            strings.pointerInputBlocked,
            Modifier.align(Alignment.Center).background(Color.Black.copy(alpha = 0.8f)).padding(12.dp),
            color = Color.White,
        )
    }
    if (useFloatingBall && !state.toolbarExpanded && LocalSessionOverlay.current != null) return
    if (useFloatingBall) {
        SessionFloatingBall(
            state = state,
            strings = strings,
            keyboard = keyboard,
            onIntent = onIntent,
            exchange = exchange,
            onQualityPresetSelected = onQualityPresetSelected,
            autoClipboard = autoClipboard,
            onToggleAutoClipboard = onToggleAutoClipboard,
            orientationLock = orientationLock,
            onOrientationLockChanged = onOrientationLockChanged,
            pointerCaptureEnabled = pointerCaptureEnabled,
            onTogglePointerCapture = onTogglePointerCapture,
            bottomInsetPx = bottomInsetPx,
        )
    } else {
        SessionFloatingToolbar(state, strings, keyboard, onIntent, Modifier.align(Alignment.TopCenter), exchange)
    }
}

internal fun handlePhysicalKey(key: KeyEvent, state: SessionUiState, onIntent: (SessionIntent) -> Unit): Boolean {
    val down = key.type == KeyEventType.KeyDown
    val up = key.type == KeyEventType.KeyUp
    val hid = if (down || up) key.toUsbHidUsage() else null
    val session = state.remote.sessionId?.takeIf { !state.textDialogVisible && state.remote.capabilities.keyboardInput }
    return if (hid != null && session != null) {
        onIntent(SessionIntent.KeyHid(hid, down, session))
        true
    } else {
        false
    }
}

@Composable
private fun SessionVideoImage(
    state: SessionUiState,
    videoSink: RemoteVideoSink?,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
) {
    if (videoSink != null) {
        VideoSurface(
            videoSink,
            Modifier.fillMaxSize().graphicsLayer {
                scaleX = state.transform.zoom
                scaleY = state.transform.zoom
                translationX = state.transform.panX
                translationY = state.transform.panY
            },
            onVideoSizeChanged = { w, h ->
                onIntent(SessionIntent.VideoSizeChanged(w, h, state.remote.selectedDisplay, state.remote.sessionId))
            },
        )
    } else {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) { AnkiText(strings.waitingVideoHint, color = Color.White) }
    }
}

@Composable
private fun VirtualCursorArrow(state: SessionUiState, painted: VideoViewport) {
    Canvas(
        Modifier
            .offset {
                IntOffset(
                    (painted.left + state.cursorX * painted.width).roundToInt(),
                    (painted.top + state.cursorY * painted.height).roundToInt(),
                )
            }.size(20.dp),
    ) {
        val path =
            Path().apply {
                moveTo(0f, 0f)
                lineTo(0f, size.height * 0.85f)
                lineTo(size.width * 0.28f, size.height * 0.62f)
                lineTo(size.width * 0.48f, size.height * 0.96f)
                lineTo(size.width * 0.64f, size.height * 0.88f)
                lineTo(size.width * 0.44f, size.height * 0.55f)
                lineTo(size.width * 0.78f, size.height * 0.52f)
                close()
            }
        drawPath(path, Color.White)
        drawPath(path, Color(0xFF111827), style = Stroke(width = 1.6.dp.toPx(), join = StrokeJoin.Round))
    }
}
