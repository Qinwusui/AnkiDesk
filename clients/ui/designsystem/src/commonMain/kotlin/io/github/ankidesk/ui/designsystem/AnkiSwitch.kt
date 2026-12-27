package io.github.ankidesk.ui.designsystem

import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.composeunstyled.Thumb
import com.composeunstyled.Track
import com.composeunstyled.UnstyledSwitch

private const val THUMB_ANIMATION_MILLIS = 150

/** An on/off switch. It has no visible label, so [accessibilityLabel] is required. */
@Composable
fun AnkiSwitch(
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    accessibilityLabel: String,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
) {
    val colors = AnkiTheme.colors
    val interactionSource = remember { MutableInteractionSource() }
    val trackColor =
        when {
            !enabled -> colors.border
            checked -> colors.primary
            else -> colors.borderStrong
        }
    val thumbColor =
        when {
            !enabled -> colors.surface.copy(alpha = 0.7f)
            else -> Color.White
        }
    UnstyledSwitch(
        checked = checked,
        onCheckedChange = onCheckedChange,
        modifier = modifier.ankiFocusRing(interactionSource, CircleShape),
        enabled = enabled,
        interactionSource = interactionSource,
        accessibilityLabel = accessibilityLabel,
    ) {
        Track(
            modifier =
                Modifier
                    .size(width = 46.dp, height = 26.dp)
                    .clip(CircleShape)
                    .background(trackColor)
                    .then(if (!checked && enabled) Modifier.border(1.dp, colors.borderStrong, CircleShape) else Modifier)
                    .padding(3.dp),
        ) {
            Thumb(
                modifier = Modifier.size(20.dp).clip(CircleShape).background(thumbColor),
                animationSpec = tween(THUMB_ANIMATION_MILLIS),
            )
        }
    }
}
