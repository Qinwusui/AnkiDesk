package io.github.ankidesk.feature.session

import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.PointerType
import androidx.compose.ui.input.pointer.isPrimaryPressed
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.isTertiaryPressed
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CancellationException
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.session.RemoteMouseButton
import kotlin.math.abs

internal const val TOUCH_HOLD_MS = 600L
private const val POINTER_HOLD_MS = 550L
private const val DOUBLE_TAP_MS = 280L
private const val MIN_SWIPE_MS = 80
private const val MAX_SWIPE_MS = 1500
private const val PINCH_STEP_THRESHOLD = 0.04f
private const val PINCH_MIN_TOTAL = 0.92f
private const val PINCH_MAX_TOTAL = 1.08f

internal data class ViewportGeometry(
    val fit: VideoViewport,
    val painted: VideoViewport,
    val size: IntSize,
    val bottomInset: Float = 0f,
)

internal fun Modifier.remoteMouseInput(
    key: Any?,
    geometry: () -> ViewportGeometry,
    onPress: () -> Unit,
    onIntent: (SessionIntent) -> Unit,
): Modifier =
    pointerInput(key) {
        val tracker = MouseInputTracker()
        try {
            awaitPointerEventScope {
                while (true) {
                    val event = awaitPointerEvent()
                    val pointer =
                        event.changes.firstOrNull {
                            it.type == PointerType.Mouse || it.type == PointerType.Stylus || it.type == PointerType.Eraser
                        }
                    if (pointer != null) {
                        if (event.type == PointerEventType.Press) onPress()
                        tracker.dispatch(event, pointer, geometry().painted, onIntent)
                    }
                }
            }
        } finally {
            onIntent(SessionIntent.ReleaseInputs)
        }
    }

private class MouseInputTracker {
    private val held = mutableSetOf<RemoteMouseButton>()

    fun dispatch(event: PointerEvent, change: PointerInputChange, viewport: VideoViewport, onIntent: (SessionIntent) -> Unit) {
        val pt = SessionViewportMath.toNormalized(change.position.x, change.position.y, viewport) ?: return
        when (event.type) {
            PointerEventType.Move -> {
                onIntent(SessionIntent.PointerHover(pt.x, pt.y))
            }

            PointerEventType.Press, PointerEventType.Release -> {
                val buttons =
                    listOf(
                        RemoteMouseButton.Left to event.buttons.isPrimaryPressed,
                        RemoteMouseButton.Right to event.buttons.isSecondaryPressed,
                        RemoteMouseButton.Middle to event.buttons.isTertiaryPressed,
                    )
                buttons.forEach { (button, down) ->
                    if ((button in held) != down) onIntent(SessionIntent.MouseButton(button, down, pt.x, pt.y))
                    if (down) held.add(button) else held.remove(button)
                }
            }

            PointerEventType.Scroll -> {
                onIntent(SessionIntent.MouseWheel(-change.scrollDelta.x, -change.scrollDelta.y, pt.x, pt.y))
            }
        }
    }
}

internal fun Modifier.remoteTouchInput(
    mode: SessionInputMode,
    key: Any?,
    geometry: () -> ViewportGeometry,
    state: () -> SessionUiState,
    onIntent: (SessionIntent) -> Unit,
): Modifier =
    pointerInput(mode, key) {
        awaitEachGesture {
            val first = awaitFirstDown(requireUnconsumed = false)
            if (first.type == PointerType.Touch || first.type == PointerType.Unknown) {
                // Keep this owner for touch-UP and cancellation, even before recomposition cancels us.
                val initialState = state()
                try {
                    imageGesture(first, mode, geometry, initialState, onIntent)
                } finally {
                    onIntent(SessionIntent.ReleaseTouchInputs(initialState.videoGeometryRevision))
                }
            }
        }
    }

private suspend fun AwaitPointerEventScope.imageGesture(
    first: PointerInputChange,
    mode: SessionInputMode,
    geometry: () -> ViewportGeometry,
    initialState: SessionUiState,
    onIntent: (SessionIntent) -> Unit,
) {
    val desktopDirect =
        mode == SessionInputMode.Direct &&
            (initialState.peerPlatform == DevicePlatform.MacOs || initialState.peerPlatform == DevicePlatform.Windows)
    var end = first.position
    var lastTime = first.uptimeMillis
    var multi = false
    var moved = false
    var cancelled = false
    var draggingLeft = false
    var transform = initialState.transform
    val geometryRevision = initialState.videoGeometryRevision
    val painted = geometry().painted
    do {
        val event = awaitPointerEvent()
        val touches = event.changes.filter { it.type == PointerType.Touch || it.type == PointerType.Unknown }
        if (touches.any { it.isConsumed }) {
            cancelled = true
            break
        }
        multi = multi || touches.count { it.pressed } > 1
        touches.firstOrNull()?.let {
            end = it.position
            lastTime = it.uptimeMillis
        }
        moved = moved || (end - first.position).getDistance() > viewConfiguration.touchSlop
        if (multi || (moved && mode == SessionInputMode.Trackpad)) {
            if (draggingLeft) {
                SessionViewportMath.toNormalized(end.x, end.y, painted)?.let {
                    onIntent(SessionIntent.MouseButton(RemoteMouseButton.Left, false, it.x, it.y))
                }
                draggingLeft = false
            }
            transform = transformedImage(event, first.position, geometry(), transform)
            onIntent(SessionIntent.TransformView(transform, geometryRevision))
            touches.forEach { it.consume() }
        } else if (desktopDirect && moved && !multi) {
            if (!draggingLeft) {
                SessionViewportMath.toNormalized(first.position.x, first.position.y, painted, false)?.let {
                    onIntent(SessionIntent.MouseButton(RemoteMouseButton.Left, true, it.x, it.y))
                    draggingLeft = true
                }
            }
            if (draggingLeft) {
                SessionViewportMath.toNormalized(end.x, end.y, painted)?.let {
                    onIntent(SessionIntent.PointerHover(it.x, it.y))
                }
            }
        }
    } while (touches.any { it.pressed })
    if (draggingLeft) {
        SessionViewportMath.toNormalized(end.x, end.y, painted)?.let {
            onIntent(SessionIntent.MouseButton(RemoteMouseButton.Left, false, it.x, it.y))
        }
    } else if (!cancelled && !multi && mode == SessionInputMode.Direct) {
        if (desktopDirect) {
            desktopDirectTap(first.position, lastTime - first.uptimeMillis, painted, onIntent)
        } else {
            directGesture(first.position, end, lastTime - first.uptimeMillis, moved, painted, geometryRevision, onIntent)
        }
    }
}

private fun desktopDirectTap(start: Offset, duration: Long, painted: VideoViewport, onIntent: (SessionIntent) -> Unit) {
    val pt = SessionViewportMath.toNormalized(start.x, start.y, painted, false) ?: return
    val button = if (duration >= TOUCH_HOLD_MS) RemoteMouseButton.Right else RemoteMouseButton.Left
    onIntent(SessionIntent.MouseButton(button, true, pt.x, pt.y))
    onIntent(SessionIntent.MouseButton(button, false, pt.x, pt.y))
}

private fun transformedImage(event: PointerEvent, start: Offset, geometry: ViewportGeometry, transform: ViewTransform): ViewTransform {
    val pan = event.calculatePan()
    val centroid = event.calculateCentroid(useCurrent = false).takeIf { it != Offset.Unspecified } ?: start
    return SessionViewTransform.gesture(
        transform,
        geometry.fit,
        geometry.size.width.toFloat(),
        geometry.size.height.toFloat(),
        centroid.x,
        centroid.y,
        event.calculateZoom(),
        pan.x,
        pan.y,
        geometry.bottomInset,
    )
}

private fun directGesture(
    start: Offset,
    end: Offset,
    duration: Long,
    moved: Boolean,
    painted: VideoViewport,
    geometryRevision: Int,
    onIntent: (SessionIntent) -> Unit,
) {
    val a = SessionViewportMath.toNormalized(start.x, start.y, painted, false) ?: return
    val b = SessionViewportMath.toNormalized(end.x, end.y, painted) ?: return
    onIntent(
        when {
            moved -> SessionIntent.DirectSwipe(a.x, a.y, b.x, b.y, duration.toInt().coerceIn(MIN_SWIPE_MS, MAX_SWIPE_MS), geometryRevision)
            duration >= TOUCH_HOLD_MS -> SessionIntent.DirectLongPress(a.x, a.y, geometryRevision)
            else -> SessionIntent.DirectTap(a.x, a.y, geometryRevision)
        },
    )
}

internal fun Modifier.fullScreenPointerInput(
    key: Any?,
    geometry: () -> ViewportGeometry,
    state: () -> SessionUiState,
    onIntent: (SessionIntent) -> Unit,
): Modifier =
    pointerInput(key) {
        var lastTapTime = 0L
        var lastTapPos = Offset.Unspecified
        val doubleTapRadius = 40.dp.toPx()
        awaitEachGesture {
            val first = awaitFirstDown(requireUnconsumed = false)
            if (first.type != PointerType.Touch && first.type != PointerType.Unknown) return@awaitEachGesture
            val initialState = state()
            val rev = initialState.videoGeometryRevision
            val isDoubleTapCandidate =
                lastTapPos != Offset.Unspecified &&
                    first.uptimeMillis - lastTapTime <= DOUBLE_TAP_MS &&
                    (first.position - lastTapPos).getDistance() <= doubleTapRadius
            var moved = false
            var fingers = 1
            var endTime = first.uptimeMillis
            var endPos = first.position
            var cancelled = false
            var dragging = false
            var pinching = false
            var cumulativeZoom = 1f
            var transform = initialState.transform

            fun sendPad(action: SessionIntent.TrackpadAction) = onIntent(SessionIntent.TrackpadInput(action, rev))
            try {
                do {
                    val event = awaitPointerEvent()
                    val touches = event.changes.filter { it.type == PointerType.Touch || it.type == PointerType.Unknown }
                    if (touches.any { it.isConsumed }) {
                        cancelled = true
                        break
                    }
                    val pressedCount = touches.count { it.pressed }
                    fingers = maxOf(fingers, pressedCount)
                    touches.firstOrNull()?.let {
                        endPos = it.position
                        endTime = it.uptimeMillis
                        moved = moved || (it.position - first.position).getDistance() > viewConfiguration.touchSlop
                    }
                    val pan = event.calculatePan()
                    val zoom = event.calculateZoom()
                    when {
                        fingers >= 3 && moved -> {
                            val centroid = event.calculateCentroid(useCurrent = false).takeIf { it != Offset.Unspecified } ?: first.position
                            val g = geometry()
                            transform =
                                SessionViewTransform.gesture(
                                    transform,
                                    g.fit,
                                    g.size.width.toFloat(),
                                    g.size.height.toFloat(),
                                    centroid.x,
                                    centroid.y,
                                    1f,
                                    pan.x,
                                    pan.y,
                                    g.bottomInset,
                                )
                            onIntent(SessionIntent.TransformView(transform, rev))
                        }

                        fingers == 2 && moved -> {
                            cumulativeZoom *= zoom
                            if (!pinching && (abs(zoom - 1f) > PINCH_STEP_THRESHOLD || cumulativeZoom !in PINCH_MIN_TOTAL..PINCH_MAX_TOTAL)) {
                                pinching = true
                            }
                            if (pinching) {
                                transform = transformedImage(event, first.position, geometry(), transform)
                                onIntent(SessionIntent.TransformView(transform, rev))
                            } else {
                                sendPad(SessionIntent.TrackpadScroll(pan.x / 48.dp.toPx(), pan.y / 48.dp.toPx()))
                            }
                        }

                        fingers == 1 && moved -> {
                            if (isDoubleTapCandidate && !dragging) {
                                dragging = true
                                sendPad(SessionIntent.SetTrackpadDragging(true))
                            }
                            if (size.width > 0 && size.height > 0) {
                                sendPad(SessionIntent.TrackpadMove(pan.x / size.width, pan.y / size.height))
                            }
                        }
                    }
                    touches.forEach { it.consume() }
                } while (touches.any { it.pressed })
                if (dragging) {
                    sendPad(SessionIntent.SetTrackpadDragging(false))
                    lastTapTime = 0L
                    lastTapPos = Offset.Unspecified
                } else if (!moved && !cancelled) {
                    if (fingers >= 2 || endTime - first.uptimeMillis >= POINTER_HOLD_MS) {
                        sendPad(SessionIntent.TrackpadSecondaryTap)
                        lastTapTime = 0L
                        lastTapPos = Offset.Unspecified
                    } else {
                        sendPad(SessionIntent.TrackpadPrimaryTap)
                        lastTapTime = endTime
                        lastTapPos = endPos
                    }
                } else {
                    lastTapTime = 0L
                    lastTapPos = Offset.Unspecified
                }
            } finally {
                if (cancelled || dragging) sendPad(SessionIntent.ReleaseInputs)
            }
        }
    }

internal fun Modifier.trackpadInput(key: Any?, onIntent: (SessionIntent) -> Unit): Modifier =
    pointerInput(key) {
        awaitEachGesture {
            val first = awaitFirstDown(requireUnconsumed = false)
            if (first.type != PointerType.Mouse) {
                try {
                    padGesture(first, onIntent)
                } catch (e: CancellationException) {
                    onIntent(SessionIntent.ReleaseInputs)
                    throw e
                }
            }
        }
    }

private suspend fun AwaitPointerEventScope.padGesture(first: PointerInputChange, onIntent: (SessionIntent) -> Unit) {
    var moved = false
    var fingers = 1
    var endTime = first.uptimeMillis
    var cancelled = false
    do {
        val event = awaitPointerEvent()
        val touches = event.changes.filter { it.type != PointerType.Mouse }
        if (touches.any { it.isConsumed }) {
            cancelled = true
            break
        }
        fingers = maxOf(fingers, touches.count { it.pressed })
        touches.firstOrNull()?.let {
            endTime = it.uptimeMillis
            moved = moved || (it.position - first.position).getDistance() > viewConfiguration.touchSlop
        }
        val delta = event.calculatePan()
        if (moved) {
            onIntent(
                if (fingers >= 2) {
                    SessionIntent.TrackpadScroll(delta.x / 48.dp.toPx(), delta.y / 48.dp.toPx())
                } else {
                    SessionIntent.TrackpadMove(delta.x / size.width, delta.y / size.height)
                },
            )
        }
        touches.forEach { it.consume() }
    } while (touches.any { it.pressed })
    if (!moved && !cancelled) {
        onIntent(
            if (fingers >= 2 || endTime - first.uptimeMillis >= TOUCH_HOLD_MS) {
                SessionIntent.TrackpadSecondaryTap
            } else {
                SessionIntent.TrackpadPrimaryTap
            },
        )
    }
    if (cancelled) onIntent(SessionIntent.ReleaseInputs)
}
