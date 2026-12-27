package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.input.OutputTransformation
import androidx.compose.foundation.text.input.TextFieldLineLimits
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.unit.dp
import com.composeunstyled.TextInput
import com.composeunstyled.UnstyledTextField

private val PASSWORD_MASK_OUTPUT =
    OutputTransformation {
        for (i in 0 until length) {
            replace(i, i + 1, "\u2022")
        }
    }

/**
 * A text input. [placeholder] is shown while the field is empty. Screen readers announce
 * [accessibilityLabel], or the placeholder when no label is given.
 */
@Composable
fun AnkiTextField(
    state: TextFieldState,
    modifier: Modifier = Modifier,
    placeholder: String? = null,
    accessibilityLabel: String? = null,
    enabled: Boolean = true,
    singleLine: Boolean = true,
    isPassword: Boolean = false,
) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    val interactionSource = remember { MutableInteractionSource() }
    val focused by interactionSource.collectIsFocusedAsState()
    UnstyledTextField(
        state = state,
        modifier =
            modifier
                .clip(shape)
                .background(if (enabled) colors.surfaceInput else colors.background)
                .border(if (focused) 2.dp else 1.dp, if (focused) colors.primary else colors.border, shape)
                .padding(horizontal = dimens.spaceMedium),
        enabled = enabled,
        accessibilityLabel = accessibilityLabel ?: placeholder,
        cursorBrush = SolidColor(colors.primary),
        textStyle = AnkiTheme.typography.body,
        lineLimits = if (singleLine) TextFieldLineLimits.SingleLine else TextFieldLineLimits.Default,
        outputTransformation = if (isPassword) PASSWORD_MASK_OUTPUT else null,
        interactionSource = interactionSource,
        textColor = if (enabled) colors.textPrimary else colors.textSecondary,
    ) {
        Box(
            modifier = Modifier.fillMaxWidth().defaultMinSize(minHeight = dimens.controlHeight),
            contentAlignment = Alignment.CenterStart,
        ) {
            TextInput(
                modifier = Modifier.fillMaxWidth(),
                placeholder = placeholder?.let { text -> { AnkiText(text, color = colors.textSecondary) } },
            )
        }
    }
}
