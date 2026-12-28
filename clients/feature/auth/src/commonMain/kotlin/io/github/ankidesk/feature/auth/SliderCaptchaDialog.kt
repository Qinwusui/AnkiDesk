package io.github.ankidesk.feature.auth

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import io.github.ankidesk.domain.auth.SliderCaptchaChallenge
import io.github.ankidesk.domain.auth.SliderTrailPoint
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme
import kotlin.math.roundToInt
import kotlin.time.TimeMark
import kotlin.time.TimeSource

private const val MAX_TRAIL_SAMPLES = 120

@Composable
internal fun SliderCaptchaDialog(
    challenge: SliderCaptchaChallenge?,
    loading: Boolean,
    errorMessage: String?,
    strings: AuthStrings,
    onSubmit: (x: Int, durationMs: Long, trail: List<SliderTrailPoint>) -> Unit,
    onRefresh: () -> Unit,
    onDismiss: () -> Unit,
) {
    val bgBitmap = remember(challenge?.bgPng) { challenge?.bgPng?.let(::decodePngImageBitmap) }
    val pieceBitmap = remember(challenge?.piecePng) { challenge?.piecePng?.let(::decodePngImageBitmap) }
    var dragFraction by remember(challenge?.challengeId) { mutableFloatStateOf(0f) }
    var dragY by remember(challenge?.challengeId) { mutableFloatStateOf(0f) }
    var dragging by remember(challenge?.challengeId) { mutableStateOf(false) }
    var dragStart by remember(challenge?.challengeId) { mutableStateOf<TimeMark?>(null) }
    val trail = remember(challenge?.challengeId) { mutableStateListOf<SliderTrailPoint>() }

    Dialog(onDismissRequest = onDismiss) {
        AnkiCard(
            modifier =
                Modifier
                    .fillMaxWidth()
                    .border(1.dp, AnkiTheme.colors.borderStrong, RoundedCornerShape(AnkiTheme.dimens.radius)),
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                AnkiText(strings.captchaTitle, style = AnkiTheme.typography.title)
                if (challenge != null && bgBitmap != null && pieceBitmap != null) {
                    val aspect = challenge.width.toFloat() / challenge.height.toFloat()
                    val maxLogicalX = (challenge.width - challenge.pieceSize).coerceAtLeast(1)
                    BoxWithConstraints(
                        Modifier
                            .fillMaxWidth()
                            .aspectRatio(aspect)
                            .clip(RoundedCornerShape(10.dp))
                            .border(1.dp, AnkiTheme.colors.border, RoundedCornerShape(10.dp)),
                    ) {
                        val density = LocalDensity.current
                        val stageW = with(density) { maxWidth.toPx() }
                        val stageH = with(density) { maxHeight.toPx() }
                        val pieceW = stageW * (challenge.pieceSize.toFloat() / challenge.width.toFloat())
                        val pieceH = stageH * (challenge.pieceSize.toFloat() / challenge.height.toFloat())
                        val pieceOffsetY = stageH * (challenge.y.toFloat() / challenge.height.toFloat())
                        val pieceOffsetX = dragFraction * (stageW - pieceW)
                        Image(
                            bitmap = bgBitmap,
                            contentDescription = null,
                            modifier = Modifier.fillMaxSize(),
                            contentScale = ContentScale.FillBounds,
                        )
                        Image(
                            bitmap = pieceBitmap,
                            contentDescription = null,
                            modifier =
                                Modifier
                                    .offset { IntOffset(pieceOffsetX.roundToInt(), pieceOffsetY.roundToInt()) }
                                    .size(
                                        width = with(density) { pieceW.toDp() },
                                        height = with(density) { pieceH.toDp() },
                                    ),
                            contentScale = ContentScale.FillBounds,
                        )
                    }
                    BoxWithConstraints(
                        Modifier
                            .fillMaxWidth()
                            .height(44.dp)
                            .clip(RoundedCornerShape(10.dp))
                            .background(AnkiTheme.colors.surfaceInput)
                            .border(1.dp, AnkiTheme.colors.border, RoundedCornerShape(10.dp)),
                    ) {
                        val density = LocalDensity.current
                        val thumbWidthDp = 44.dp
                        val trackPx = with(density) { (maxWidth - thumbWidthDp).toPx() }.coerceAtLeast(1f)
                        val thumbPx = dragFraction * trackPx
                        val fillWidthDp = with(density) { (thumbPx + with(density) { thumbWidthDp.toPx() } * 0.5f).toDp() }
                        Box(
                            Modifier
                                .fillMaxHeight()
                                .width(fillWidthDp)
                                .background(AnkiTheme.colors.primary.copy(alpha = 0.2f)),
                        )
                        if (!dragging && dragFraction == 0f) {
                            AnkiText(
                                strings.captchaHint,
                                modifier = Modifier.align(Alignment.Center).padding(start = 32.dp),
                                color = AnkiTheme.colors.textSecondary,
                            )
                        }
                        Box(
                            modifier =
                                Modifier
                                    .offset { IntOffset(thumbPx.roundToInt(), 0) }
                                    .width(thumbWidthDp)
                                    .fillMaxHeight()
                                    .clip(RoundedCornerShape(9.dp))
                                    .background(AnkiTheme.colors.primary)
                                    .pointerInput(challenge.challengeId, loading) {
                                        if (loading) return@pointerInput
                                        detectDragGestures(
                                            onDragStart = {
                                                dragging = true
                                                dragFraction = 0f
                                                dragY = 0f
                                                dragStart = TimeSource.Monotonic.markNow()
                                                trail.clear()
                                                trail.add(SliderTrailPoint(0, 0, 0))
                                            },
                                            onDrag = { change, dragAmount ->
                                                change.consume()
                                                val nextPx = (dragFraction * trackPx + dragAmount.x).coerceIn(0f, trackPx)
                                                dragFraction = nextPx / trackPx
                                                dragY += dragAmount.y
                                                val dt = dragStart?.elapsedNow()?.inWholeMilliseconds?.toInt() ?: 0
                                                val dx = (dragFraction * maxLogicalX).roundToInt()
                                                if (trail.size < MAX_TRAIL_SAMPLES) {
                                                    trail.add(SliderTrailPoint(dx, dragY.roundToInt(), dt))
                                                }
                                            },
                                            onDragEnd = {
                                                dragging = false
                                                val duration = dragStart?.elapsedNow()?.inWholeMilliseconds ?: 0L
                                                val x = (dragFraction * maxLogicalX).roundToInt()
                                                onSubmit(x, duration, trail.toList())
                                            },
                                            onDragCancel = {
                                                dragging = false
                                                dragFraction = 0f
                                                trail.clear()
                                            },
                                        )
                                    },
                            contentAlignment = Alignment.Center,
                        ) {
                            AnkiText("→", color = AnkiTheme.colors.onPrimary, style = AnkiTheme.typography.label)
                        }
                    }
                } else {
                    Box(
                        Modifier
                            .fillMaxWidth()
                            .height(150.dp)
                            .clip(RoundedCornerShape(10.dp))
                            .background(AnkiTheme.colors.surfaceInput),
                        contentAlignment = Alignment.Center,
                    ) {
                        AnkiText(strings.captchaLoading, color = AnkiTheme.colors.textSecondary)
                    }
                }
                if (errorMessage != null) {
                    AnkiText(errorMessage, color = AnkiTheme.colors.danger)
                }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    AnkiButton(
                        text = strings.captchaRefresh,
                        onClick = onRefresh,
                        modifier = Modifier.weight(1f),
                        enabled = !loading,
                        variant = AnkiButtonVariant.Secondary,
                        icon = AnkiIconType.Refresh,
                    )
                    AnkiButton(
                        text = strings.captchaCancel,
                        onClick = onDismiss,
                        modifier = Modifier.weight(1f),
                        variant = AnkiButtonVariant.Secondary,
                    )
                }
            }
        }
    }
}
