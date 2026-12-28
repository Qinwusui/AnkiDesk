package io.github.ankidesk.feature.session

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import kotlinx.coroutines.delay
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.RelayStatus
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiSwitch
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme
import kotlin.math.roundToInt

@Composable
internal fun SessionStatusCard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    canRememberPassword: Boolean = false,
    onRetryPassword: ((String, Boolean, ConnectionPasswordKind) -> Unit)? = null,
) {
    val remote = state.remote
    val failed = remote.phase == RemoteSessionPhase.Failed
    val needsPassword = remote.passwordRejected || remote.passwordRequired
    Box(
        Modifier.fillMaxWidth().windowInsetsPadding(WindowInsets.safeDrawing.union(WindowInsets.ime)).padding(24.dp),
        contentAlignment = Alignment.Center,
    ) {
        AnkiCard(Modifier.widthIn(max = 440.dp).fillMaxWidth()) {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                AnkiText(remote.peerDeviceName.ifBlank { remote.peerDeviceId.orEmpty() }, style = AnkiTheme.typography.title)
                AnkiText(
                    statusLabel(remote, strings),
                    color = if (failed) AnkiTheme.colors.danger else AnkiTheme.colors.textSecondary,
                )
                if (remote.phase == RemoteSessionPhase.Reconnecting) {
                    AnkiText(
                        "${remote.reconnectSecondsRemaining}s · ${strings.attempt} ${remote.reconnectAttempt}",
                        color = AnkiTheme.colors.primary,
                    )
                }
                if (remote.retryAfterSeconds >
                    0
                ) {
                    AnkiText("${strings.retryPrefix}${remote.retryAfterSeconds}s", color = AnkiTheme.colors.danger)
                }
                if (failed && needsPassword && onRetryPassword != null) {
                    key(remote.sessionId) { RetryPasswordField(strings, canRememberPassword, onRetryPassword) }
                }
                if (failed && remote.retryAvailable) AnkiButton(strings.retry, { onIntent(SessionIntent.Retry) }, Modifier.fillMaxWidth())
                AnkiButton(if (failed) strings.closeButton else strings.cancelButton, {
                    onIntent(SessionIntent.Disconnect)
                }, Modifier.fillMaxWidth(), variant = AnkiButtonVariant.Danger)
            }
        }
    }
}

private fun statusLabel(remote: RemoteSessionState, strings: SessionStrings): String =
    when {
        remote.relayStatus == RelayStatus.Denied ->
            if (strings.isZh) "中继暂不可用，请稍后重试或尝试直连。" else "Relay unavailable. Try again later or connect directly."
        remote.relayStatus == RelayStatus.Stopped ->
            if (strings.isZh) "中继授权已结束，可重试直连。" else "Relay authorization ended. You can retry a direct connection."
        remote.relayStatus == RelayStatus.Requested && remote.phase != RemoteSessionPhase.Failed ->
            if (strings.isZh) "正在申请中继连接…" else "Requesting relay access…"
        remote.phase == RemoteSessionPhase.Reconnecting -> strings.reconnecting
        remote.hostBusy -> strings.hostBusy
        remote.codeDisabled -> strings.codeDisabled
        remote.savedPasswordCleared -> strings.savedPasswordCleared
        remote.passwordRejected -> strings.passwordRejected
        remote.passwordRequired -> strings.passwordRequired
        else -> strings.phaseLabel(remote.phase)
    }

@Composable
private fun RetryPasswordField(strings: SessionStrings, canRemember: Boolean, retry: (String, Boolean, ConnectionPasswordKind) -> Unit) {
    val password = remember { TextFieldState() }
    var rememberPassword by remember { mutableStateOf(false) }
    AnkiTextField(
        password,
        Modifier.fillMaxWidth(),
        placeholder = strings.reenterPassword,
        isPassword = true,
    )
    if (canRemember) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            AnkiText(strings.rememberPassword)
            AnkiSwitch(rememberPassword, { rememberPassword = it }, accessibilityLabel = strings.rememberPassword)
        }
    }
    AnkiButton(strings.retry, {
        val entered = password.text.toString()
        password.edit { replace(0, length, "") }
        retry(entered, rememberPassword, ConnectionPasswordKind.Permanent)
    }, Modifier.fillMaxWidth(), enabled = password.text.isNotBlank())
}

@Composable
internal fun SessionControl(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    danger: Boolean = false,
    accessibilityLabel: String? = null,
) {
    val colors = AnkiTheme.colors
    val shape = RoundedCornerShape(10.dp)
    val bgColor =
        when {
            danger -> colors.dangerSurface
            selected -> colors.primary
            else -> colors.surfaceInput
        }
    val borderColor =
        when {
            danger -> colors.danger.copy(alpha = 0.45f)
            selected -> colors.primary
            else -> colors.border
        }
    val fgColor =
        when {
            danger -> colors.danger
            selected -> colors.onPrimary
            else -> colors.textPrimary
        }
    Box(
        modifier
            .clip(shape)
            .background(bgColor)
            .border(1.dp, borderColor, shape)
            .semantics {
                this.selected = selected
                if (accessibilityLabel != null) contentDescription = accessibilityLabel
            }.clickable(
                role = Role.Button,
                onClick = onClick,
            ).defaultMinSize(minWidth = 48.dp, minHeight = 48.dp)
            .padding(horizontal = 10.dp, vertical = 7.dp),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(
            text,
            style = AnkiTheme.typography.label.copy(color = fgColor),
            maxLines = 1,
        )
    }
}

@Composable
internal fun SessionSurface(modifier: Modifier, content: @Composable () -> Unit) {
    val shape = RoundedCornerShape(18.dp)
    Box(
        modifier
            .shadow(4.dp, shape)
            .clip(shape)
            .background(AnkiTheme.colors.surface)
            .border(1.dp, AnkiTheme.colors.borderStrong, shape)
            .padding(6.dp),
    ) { content() }
}

@Composable
internal fun SessionFloatingToolbar(
    state: SessionUiState,
    strings: SessionStrings,
    keyboard: SessionKeyboardButton?,
    onIntent: (SessionIntent) -> Unit,
    modifier: Modifier,
    exchange: (@Composable () -> Unit)? = null,
) {
    Box(modifier.windowInsetsPadding(WindowInsets.safeDrawing).padding(horizontal = 10.dp, vertical = 8.dp)) {
        SessionSurface(Modifier.widthIn(max = 820.dp)) {
            if (keyboard?.selected == true) {
                SessionControl(keyboard.label, keyboard.onClick, selected = true)
            } else if (!state.toolbarExpanded) {
                SessionControl("⌄  ${strings.showToolbar}", { onIntent(SessionIntent.SetToolbarExpanded(true)) })
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        ToolbarStatus(state, strings, Modifier.weight(1f)) { onIntent(SessionIntent.ToggleLatency) }
                        SessionControl(strings.hideToolbar, { onIntent(SessionIntent.SetToolbarExpanded(false)) })
                    }
                    if (state.latencyVisible) {
                        val value = state.remote.roundTripTimeMillis?.let { "$it ms" } ?: strings.latencyUnavailable
                        AnkiText(
                            "${strings.latencyLabel} · $value",
                            Modifier.align(Alignment.End).padding(end = 8.dp, bottom = 4.dp),
                            color = AnkiTheme.colors.primary,
                            style = AnkiTheme.typography.label,
                        )
                    }
                    SessionActions(state, strings, keyboard, onIntent, exchange)
                }
            }
        }
    }
}

@Composable
private fun SessionActions(
    state: SessionUiState,
    strings: SessionStrings,
    keyboard: SessionKeyboardButton?,
    onIntent: (SessionIntent) -> Unit,
    exchange: (@Composable () -> Unit)?,
) {
    Row(
        Modifier.horizontalScroll(rememberScrollState()),
        horizontalArrangement = Arrangement.spacedBy(5.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        val trackpad = state.inputMode == SessionInputMode.Trackpad
        val remote = state.remote
        val session = remote.sessionId
        if (remote.displayCount > 1 && session != null) {
            if (remote.switchingDisplay) {
                SessionControl(strings.switchingDisplay, {})
            } else {
                for (index in 0 until remote.displayCount) {
                    SessionControl("${strings.displayLabel} ${index + 1}", {
                        onIntent(SessionIntent.SelectDisplay(session, index))
                    }, selected = remote.selectedDisplay == index)
                }
            }
        }
        SessionControl(strings.directMode, { onIntent(SessionIntent.SetInputMode(SessionInputMode.Direct)) }, selected = !trackpad)
        SessionControl(strings.trackpadMode, { onIntent(SessionIntent.SetInputMode(SessionInputMode.Trackpad)) }, selected = trackpad)
        if (keyboard != null) SessionControl(keyboard.label, keyboard.onClick, selected = keyboard.selected)
        if (state.remote.capabilities.systemActions) {
            SessionControl(strings.actionBack, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Back)) })
            SessionControl(strings.actionHome, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Home)) })
            SessionControl(strings.actionRecents, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Recents)) })
        }
        if (state.remote.capabilities.secureAttention) {
            SessionControl(strings.actionCtrlAltDel, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.CtrlAltDel)) })
        }
        exchange?.invoke()
        SessionControl(strings.fit, { onIntent(SessionIntent.ResetView) })
        if (trackpad) {
            SessionControl(if (state.trackpadVisible) strings.hidePad else strings.showPad, {
                onIntent(SessionIntent.SetTrackpadVisible(!state.trackpadVisible))
            })
        }
        SessionControl(strings.disconnectButton, { onIntent(SessionIntent.Disconnect) }, danger = true)
    }
}

@Composable
private fun ToolbarStatus(state: SessionUiState, strings: SessionStrings, modifier: Modifier, toggleLatency: () -> Unit) {
    val status =
        listOf(
            if (state.remote.usingRelay) {
                if (strings.isZh) "中继" else "Relay"
            } else {
                if (strings.isZh) "直连" else "Direct"
            },
            state.remote.peerDeviceName,
            state.remote.negotiatedCodec,
        ).filter { it.isNotBlank() }.joinToString(" · ")
    Row(modifier.padding(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(8.dp).background(AnkiTheme.colors.success, androidx.compose.foundation.shape.CircleShape))
        BasicText(
            status,
            Modifier.weight(1f).padding(start = 8.dp),
            style = AnkiTheme.typography.label.copy(color = AnkiTheme.colors.textSecondary),
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
        ToolbarLatencyIcon(strings.latencyLabel, state.latencyVisible, toggleLatency)
    }
}

private const val CLOCK_MINUTE_Y = 0.23f
private const val CLOCK_HOUR_X = 0.72f
private const val CLOCK_HOUR_Y = 0.61f

@Composable
private fun ToolbarLatencyIcon(label: String, expanded: Boolean, onClick: () -> Unit) {
    val color = if (expanded) AnkiTheme.colors.onPrimary else AnkiTheme.colors.primary
    Box(
        Modifier
            .size(48.dp)
            .clip(RoundedCornerShape(14.dp))
            .background(if (expanded) AnkiTheme.colors.primary else AnkiTheme.colors.surface.copy(alpha = 0f))
            .semantics {
                contentDescription = label
                selected = expanded
            }.clickable(role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Canvas(Modifier.size(19.dp)) {
            val strokeWidth = 1.6.dp.toPx()
            drawCircle(color, radius = center.x - strokeWidth / 2, style = Stroke(strokeWidth))
            drawLine(color, center, Offset(center.x, size.height * CLOCK_MINUTE_Y), strokeWidth, StrokeCap.Round)
            drawLine(color, center, Offset(size.width * CLOCK_HOUR_X, size.height * CLOCK_HOUR_Y), strokeWidth, StrokeCap.Round)
        }
    }
}

private const val BALL_IDLE_DIM_MS = 4_000L

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun SessionFloatingBall(
    state: SessionUiState,
    strings: SessionStrings,
    keyboard: SessionKeyboardButton?,
    onIntent: (SessionIntent) -> Unit,
    exchange: (@Composable () -> Unit)? = null,
    onQualityPresetSelected: ((VideoQualityPreset) -> Unit)? = null,
    autoClipboard: Boolean? = null,
    onToggleAutoClipboard: ((Boolean) -> Unit)? = null,
    orientationLock: String? = null,
    onOrientationLockChanged: ((String) -> Unit)? = null,
    pointerCaptureEnabled: Boolean = false,
    onTogglePointerCapture: ((Boolean) -> Unit)? = null,
    bottomInsetPx: Float = 0f,
) {
    val zh = strings.isZh
    fun label(c: String, e: String) = if (zh) c else e
    val density = LocalDensity.current
    var snapRight by remember { mutableStateOf(true) }
    var fractionY by remember { mutableFloatStateOf(0.24f) }
    var dragging by remember { mutableStateOf(false) }
    var dragOffsetX by remember { mutableFloatStateOf(0f) }
    var dragOffsetY by remember { mutableFloatStateOf(0f) }
    var dimmed by remember { mutableStateOf(false) }

    LaunchedEffect(state.toolbarExpanded, dragging) {
        dimmed = false
        if (!state.toolbarExpanded && !dragging) {
            delay(BALL_IDLE_DIM_MS)
            dimmed = true
        }
    }
    val targetAlpha by animateFloatAsState(
        targetValue = if (dimmed && !state.toolbarExpanded && !dragging) 0.45f else 0.96f,
        animationSpec = tween(250),
    )
    val safeBottomPx = WindowInsets.safeDrawing.getBottom(density).toFloat()
    val effectiveBottomInset = (bottomInsetPx - safeBottomPx).coerceAtLeast(0f)
    val expandBarAction = keyboard?.onExpandBar
    val openKeyboardAction = keyboard?.takeIf { !it.selected && !state.fullKeyboardVisible }?.let { kb -> { kb.onClick() } }
    val showBottomAction = expandBarAction != null || openKeyboardAction != null

    BoxWithConstraints(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
        val containerW = with(density) { maxWidth.toPx() }
        val containerH = with(density) { maxHeight.toPx() }
        val pillW = with(density) { 44.dp.toPx() }
        val pillH = with(density) { (if (showBottomAction) 81.dp else 44.dp).toPx() }
        val marginPx = with(density) { 10.dp.toPx() }
        val maxY = (containerH - effectiveBottomInset - pillH - marginPx).coerceAtLeast(marginPx)
        val anchorX = if (snapRight) (containerW - pillW - marginPx).coerceAtLeast(marginPx) else marginPx
        val anchorY = (fractionY * maxY).coerceIn(marginPx, maxY)

        if (!state.toolbarExpanded) {
            val pillShape = if (showBottomAction) RoundedCornerShape(22.dp) else CircleShape
            Column(
                Modifier
                    .offset {
                        val x = (anchorX + if (dragging) dragOffsetX else 0f).coerceIn(0f, (containerW - pillW).coerceAtLeast(0f))
                        val y = (anchorY + if (dragging) dragOffsetY else 0f).coerceIn(0f, (containerH - pillH).coerceAtLeast(0f))
                        IntOffset(x.roundToInt(), y.roundToInt())
                    }.width(44.dp)
                    .height(if (showBottomAction) 81.dp else 44.dp)
                    .alpha(targetAlpha)
                    .shadow(4.dp, pillShape)
                    .clip(pillShape)
                    .background(AnkiTheme.colors.surface)
                    .border(1.dp, AnkiTheme.colors.borderStrong, pillShape)
                    .pointerInput(containerW, containerH, effectiveBottomInset, showBottomAction) {
                        detectDragGestures(
                            onDragStart = {
                                dragging = true
                                dimmed = false
                                dragOffsetX = 0f
                                dragOffsetY = 0f
                            },
                            onDragEnd = {
                                val finalX = anchorX + dragOffsetX + pillW / 2f
                                val finalY = (anchorY + dragOffsetY).coerceIn(marginPx, maxY)
                                snapRight = finalX >= containerW / 2f
                                fractionY = if (maxY > marginPx) (finalY / maxY).coerceIn(0f, 1f) else 0.24f
                                dragOffsetX = 0f
                                dragOffsetY = 0f
                                dragging = false
                            },
                            onDragCancel = {
                                dragOffsetX = 0f
                                dragOffsetY = 0f
                                dragging = false
                            },
                        ) { change, dragAmount ->
                            change.consume()
                            dragOffsetX += dragAmount.x
                            dragOffsetY += dragAmount.y
                        }
                    },
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Box(
                    Modifier
                        .fillMaxWidth()
                        .height(if (showBottomAction) 40.dp else 44.dp)
                        .semantics { contentDescription = strings.showToolbar }
                        .clickable(role = Role.Button) {
                            dimmed = false
                            onIntent(SessionIntent.SetToolbarExpanded(true))
                        },
                    contentAlignment = Alignment.Center,
                ) {
                    Box(Modifier.size(10.dp).clip(CircleShape).background(AnkiTheme.colors.primary))
                }
                if (expandBarAction != null) {
                    Box(Modifier.fillMaxWidth().padding(horizontal = 8.dp).height(1.dp).background(AnkiTheme.colors.border))
                    Box(
                        Modifier
                            .fillMaxWidth()
                            .height(40.dp)
                            .background(AnkiTheme.colors.accentTint)
                            .semantics { contentDescription = label("展开快捷栏", "Show shortcut bar") }
                            .clickable(role = Role.Button) {
                                dimmed = false
                                expandBarAction()
                            },
                        contentAlignment = Alignment.Center,
                    ) {
                        BasicText("⌘", style = AnkiTheme.typography.label.copy(color = AnkiTheme.colors.primary), maxLines = 1)
                    }
                } else if (openKeyboardAction != null) {
                    Box(Modifier.fillMaxWidth().padding(horizontal = 8.dp).height(1.dp).background(AnkiTheme.colors.border))
                    Box(
                        Modifier
                            .fillMaxWidth()
                            .height(40.dp)
                            .semantics { contentDescription = keyboard.label }
                            .clickable(role = Role.Button) {
                                dimmed = false
                                openKeyboardAction()
                            },
                        contentAlignment = Alignment.Center,
                    ) {
                        AnkiIcon(AnkiIconType.Keyboard, tint = AnkiTheme.colors.primary, size = 18.dp)
                    }
                }
            }
        } else {
            Box(
                Modifier
                    .fillMaxSize()
                    .background(Color.Black.copy(alpha = 0.24f))
                    .clickable { onIntent(SessionIntent.SetToolbarExpanded(false)) },
            )
            SessionSurface(
                Modifier
                    .align(Alignment.TopCenter)
                    .padding(horizontal = 12.dp, vertical = 12.dp)
                    .widthIn(max = 560.dp)
                    .fillMaxWidth()
                    .heightIn(max = maxHeight - 24.dp),
            ) {
                Column(
                    Modifier.verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        ToolbarStatus(state, strings, Modifier.weight(1f)) { onIntent(SessionIntent.ToggleLatency) }
                        SessionControl(strings.hideToolbar, { onIntent(SessionIntent.SetToolbarExpanded(false)) })
                    }
                    if (state.videoWidth > 0 && state.videoHeight > 0 || state.latencyVisible) {
                        val rttText = state.remote.roundTripTimeMillis?.let { "$it ms" } ?: strings.latencyUnavailable
                        val resText = if (state.videoWidth > 0 && state.videoHeight > 0) "${state.videoWidth}×${state.videoHeight}" else ""
                        val detail = listOf(resText, "${strings.latencyLabel} $rttText").filter(String::isNotBlank).joinToString(" · ")
                        AnkiText(detail, Modifier.padding(horizontal = 8.dp), color = AnkiTheme.colors.primary, style = AnkiTheme.typography.label)
                    }
                    val trackpad = state.inputMode == SessionInputMode.Trackpad
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        SessionControl(
                            label("虚拟鼠标", "Pointer"),
                            { onIntent(SessionIntent.SetInputMode(SessionInputMode.Trackpad)) },
                            selected = trackpad,
                        )
                        SessionControl(
                            strings.directMode,
                            { onIntent(SessionIntent.SetInputMode(SessionInputMode.Direct)) },
                            selected = !trackpad,
                        )
                        if (trackpad) {
                            SessionControl(
                                if (state.trackpadDragging) strings.releaseDrag else strings.drag,
                                { onIntent(SessionIntent.ToggleTrackpadDrag) },
                                selected = state.trackpadDragging,
                            )
                        }
                        if (onTogglePointerCapture != null) {
                            SessionControl(
                                label("锁定鼠标", "Capture mouse"),
                                { onTogglePointerCapture(!pointerCaptureEnabled) },
                                selected = pointerCaptureEnabled,
                            )
                        }
                    }
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        if (keyboard != null) {
                            SessionControl(
                                keyboard.label,
                                {
                                    if (!keyboard.selected) {
                                        onIntent(SessionIntent.SetFullKeyboardVisible(false))
                                        onIntent(SessionIntent.SetToolbarExpanded(false))
                                        keyboard.onClick()
                                    } else {
                                        keyboard.onClick()
                                        onIntent(SessionIntent.SetToolbarExpanded(false))
                                    }
                                },
                                selected = keyboard.selected,
                            )
                        }
                        SessionControl(
                            label("全尺寸键盘", "Full keyboard"),
                            {
                                if (keyboard?.selected == true) keyboard.onClick()
                                onIntent(SessionIntent.SetFullKeyboardVisible(!state.fullKeyboardVisible))
                                onIntent(SessionIntent.SetToolbarExpanded(false))
                            },
                            selected = state.fullKeyboardVisible,
                        )
                        exchange?.invoke()
                    }
                    val session = state.remote.sessionId
                    if (state.remote.displayCount > 1 && session != null) {
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            if (state.remote.switchingDisplay) {
                                SessionControl(strings.switchingDisplay, {})
                            } else {
                                for (index in 0 until state.remote.displayCount) {
                                    SessionControl(
                                        "${strings.displayLabel} ${index + 1}",
                                        { onIntent(SessionIntent.SelectDisplay(session, index)) },
                                        selected = state.remote.selectedDisplay == index,
                                    )
                                }
                            }
                        }
                    }
                    if (onQualityPresetSelected != null) {
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            listOf(
                                VideoQualityPreset.Smart to label("智能", "Smart"),
                                VideoQualityPreset.Smooth to label("流畅", "Smooth"),
                                VideoQualityPreset.Detail to label("高清", "Detail"),
                            ).forEach { (preset, title) ->
                                SessionControl(title, { onQualityPresetSelected(preset) }, selected = state.remote.qualityPreset == preset)
                            }
                        }
                    }
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        listOf(
                            DisplayScaleMode.Fit to label("适应", "Fit"),
                            DisplayScaleMode.Fill to label("填充", "Fill"),
                            DisplayScaleMode.OneToOne to "1:1",
                        ).forEach { (mode, title) ->
                            SessionControl(title, { onIntent(SessionIntent.SetScaleMode(mode)) }, selected = state.scaleMode == mode)
                        }
                    }
                    if (onOrientationLockChanged != null && orientationLock != null) {
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            listOf(
                                "auto_landscape" to label("自动横屏", "Auto land"),
                                "landscape" to label("横屏", "Landscape"),
                                "portrait" to label("竖屏", "Portrait"),
                                "sensor" to label("跟随", "Sensor"),
                            ).forEach { (key, title) ->
                                SessionControl(title, { onOrientationLockChanged(key) }, selected = orientationLock == key)
                            }
                        }
                    }
                    if (autoClipboard != null && onToggleAutoClipboard != null) {
                        Row(
                            Modifier.fillMaxWidth().padding(horizontal = 8.dp),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            AnkiText(label("自动同步剪贴板", "Auto-sync clipboard"))
                            AnkiSwitch(autoClipboard, onToggleAutoClipboard, accessibilityLabel = label("自动同步剪贴板", "Auto-sync clipboard"))
                        }
                    }
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        if (state.remote.capabilities.systemActions) {
                            SessionControl(strings.actionBack, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Back)) })
                            SessionControl(strings.actionHome, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Home)) })
                            SessionControl(strings.actionRecents, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.Recents)) })
                        }
                        if (state.remote.capabilities.secureAttention) {
                            SessionControl(strings.actionCtrlAltDel, { onIntent(SessionIntent.SystemAction(RemoteSystemAction.CtrlAltDel)) })
                        }
                        Box(Modifier.weight(1f))
                        SessionControl(strings.disconnectButton, { onIntent(SessionIntent.Disconnect) }, danger = true)
                    }
                }
            }
        }
    }
}

private const val DIALOG_FOCUS_DELAY_MS = 120L

@Composable
internal fun SessionTextInputDialog(visible: Boolean, strings: SessionStrings, onIntent: (SessionIntent) -> Unit) {
    val textState = rememberTextFieldState()
    val focus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    LaunchedEffect(visible) {
        if (visible) {
            kotlinx.coroutines.delay(DIALOG_FOCUS_DELAY_MS)
            runCatching {
                focus.requestFocus()
                keyboard?.show()
            }
        } else {
            keyboard?.hide()
        }
    }
    if (visible) {
        Dialog(onDismissRequest = {
            onIntent(SessionIntent.SetTextDialogVisible(false))
        }, properties = sessionDialogProperties()) {
            BoxWithConstraints(
                Modifier
                    .fillMaxSize()
                    .windowInsetsPadding(WindowInsets.safeDrawing.union(WindowInsets.ime))
                    .padding(8.dp),
            ) {
                Column(
                    Modifier
                        .align(Alignment.Center)
                        .widthIn(max = 560.dp)
                        .fillMaxWidth()
                        .heightIn(max = maxHeight)
                        .clip(RoundedCornerShape(20.dp))
                        .background(AnkiTheme.colors.surface)
                        .verticalScroll(rememberScrollState())
                        .padding(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        AnkiText(strings.textInputTitle, Modifier.weight(1f), style = AnkiTheme.typography.label)
                        SessionControl(strings.cancelButton, { onIntent(SessionIntent.SetTextDialogVisible(false)) })
                    }
                    Row(
                        Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        AnkiTextField(textState, Modifier.weight(1f).focusRequester(focus), placeholder = strings.textInputPlaceholder)
                        AnkiButton(strings.sendTextButton, {
                            val text = textState.text.toString()
                            textState.edit { replace(0, length, "") }
                            onIntent(SessionIntent.SendText(text))
                        }, enabled = textState.text.isNotEmpty())
                    }
                }
            }
        }
    }
}
