package io.github.ankidesk.ui.designsystem

import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.unit.dp
import com.composeunstyled.DialogPanel
import com.composeunstyled.Scrim
import com.composeunstyled.UnstyledDialog

/**
 * A modal dialog with a title. It is shown while [visible] is true. [onDismissRequest] is called
 * when the user presses Escape or Back, or clicks outside the dialog. Needs [AnkiAppRoot] above it.
 */
@Composable
fun AnkiDialog(
    visible: Boolean,
    onDismissRequest: () -> Unit,
    title: String,
    modifier: Modifier = Modifier,
    content: @Composable () -> Unit,
) {
    val colors = AnkiTheme.colors
    val dimens = AnkiTheme.dimens
    val shape = RoundedCornerShape(dimens.radius)
    UnstyledDialog(
        visible = visible,
        onDismissRequest = onDismissRequest,
        overlay = { Scrim(enter = fadeIn(), exit = fadeOut()) },
    ) {
        DialogPanel(
            modifier =
                modifier
                    .widthIn(max = 420.dp)
                    .shadow(elevation = dimens.cardElevation * 2, shape = shape, clip = false)
                    .clip(shape)
                    .background(colors.surface)
                    .padding(dimens.spaceLarge),
            paneTitle = title,
            enter = fadeIn(),
            exit = fadeOut(),
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(dimens.spaceMedium)) {
                AnkiText(title, style = AnkiTheme.typography.title)
                content()
            }
        }
    }
}
