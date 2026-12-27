package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import com.composeunstyled.UnstyledButton
import com.composeunstyled.focusRing

@Composable
fun AnkiText(
    text: String,
    modifier: Modifier = Modifier,
    style: TextStyle = AnkiTheme.typography.body,
    color: Color = AnkiTheme.colors.textPrimary,
) {
    BasicText(text = text, modifier = modifier, style = style.copy(color = color))
}

/** The ring every focusable component shows while it has keyboard focus. */
@Composable
internal fun Modifier.ankiFocusRing(interactionSource: InteractionSource, shape: Shape): Modifier =
    focusRing(interactionSource = interactionSource, width = 2.dp, color = AnkiTheme.colors.primary, shape = shape, offset = 2.dp)

@Composable
fun AnkiButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    variant: AnkiButtonVariant = AnkiButtonVariant.Primary,
    icon: AnkiIconType? = null,
) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    val interactionSource = remember { MutableInteractionSource() }
    val bgColor =
        when {
            !enabled -> colors.border
            variant == AnkiButtonVariant.Primary -> colors.primary
            variant == AnkiButtonVariant.Secondary -> colors.surfaceInput
            else -> colors.dangerFill
        }
    val fgColor =
        when {
            !enabled -> colors.textSecondary
            variant == AnkiButtonVariant.Secondary -> colors.textPrimary
            variant == AnkiButtonVariant.Primary -> colors.onPrimary
            else -> Color.White
        }
    val borderMod =
        if (variant == AnkiButtonVariant.Secondary && enabled) {
            Modifier.border(1.dp, colors.border, shape)
        } else {
            Modifier
        }
    UnstyledButton(
        onClick = onClick,
        enabled = enabled,
        contentPadding = PaddingValues(horizontal = dimens.spaceMedium),
        modifier =
            modifier
                .defaultMinSize(minHeight = dimens.controlHeight)
                .ankiFocusRing(interactionSource, shape)
                .clip(shape)
                .background(bgColor)
                .then(borderMod),
        indication = LocalIndication.current,
        interactionSource = interactionSource,
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            if (icon != null) {
                AnkiIcon(icon, tint = fgColor, size = 16.dp)
            }
            AnkiText(
                text = text,
                style = AnkiTheme.typography.label,
                color = fgColor,
            )
        }
    }
}

/** Pure-icon matte button with accessible description and 44dp minimum touch target. */
@Composable
fun AnkiIconButton(
    icon: AnkiIconType,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    selected: Boolean = false,
    danger: Boolean = false,
) {
    val colors = AnkiTheme.colors
    val shape = RoundedCornerShape(10.dp)
    val interactionSource = remember { MutableInteractionSource() }
    val bgColor =
        when {
            !enabled -> colors.border
            danger -> colors.dangerSurface
            selected -> colors.accentTint
            else -> colors.surfaceInput
        }
    val borderColor =
        when {
            !enabled -> colors.border
            danger -> colors.danger.copy(alpha = 0.45f)
            selected -> colors.accentBorder
            else -> colors.border
        }
    val tint =
        when {
            !enabled -> colors.textSecondary
            danger -> colors.danger
            selected -> colors.primary
            else -> colors.textPrimary
        }
    UnstyledButton(
        onClick = onClick,
        enabled = enabled,
        contentPadding = PaddingValues(0.dp),
        modifier =
            modifier
                .size(44.dp)
                .ankiFocusRing(interactionSource, shape)
                .semantics {
                    this.contentDescription = contentDescription
                    this.selected = selected
                }.clip(shape)
                .background(bgColor)
                .border(1.dp, borderColor, shape),
        indication = LocalIndication.current,
        interactionSource = interactionSource,
    ) {
        Box(contentAlignment = Alignment.Center) {
            AnkiIcon(icon, tint = tint, size = 18.dp)
        }
    }
}

/** A 100% opaque flat matte card with a crisp 1dp hairline border. */
@Composable
fun AnkiCard(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    Box(
        modifier =
            modifier
                .clip(shape)
                .background(colors.surface)
                .border(1.dp, colors.border, shape)
                .padding(dimens.spaceLarge),
    ) {
        content()
    }
}
