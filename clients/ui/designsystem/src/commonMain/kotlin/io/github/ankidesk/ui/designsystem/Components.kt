package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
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
) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    val interactionSource = remember { MutableInteractionSource() }
    val bgColor =
        when {
            !enabled -> colors.border
            variant == AnkiButtonVariant.Primary -> colors.primary
            variant == AnkiButtonVariant.Secondary -> colors.surface
            else -> colors.danger
        }
    val fgColor =
        when {
            !enabled -> colors.textSecondary
            variant == AnkiButtonVariant.Secondary -> colors.textPrimary
            else -> colors.onPrimary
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
        AnkiText(
            text = text,
            style = AnkiTheme.typography.label,
            color = fgColor,
        )
    }
}

/** A raised surface: soft shadow, rounded corners, no outline. */
@Composable
fun AnkiCard(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    Box(
        modifier =
            modifier
                .shadow(elevation = dimens.cardElevation, shape = shape, clip = false)
                .clip(shape)
                .background(colors.surface)
                .padding(dimens.spaceLarge),
    ) {
        content()
    }
}
