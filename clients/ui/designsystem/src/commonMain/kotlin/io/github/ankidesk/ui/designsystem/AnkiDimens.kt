package io.github.ankidesk.ui.designsystem

import androidx.compose.runtime.Immutable
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/** Sizes shared by all components. [space] is the base spacing step; the larger steps are multiples of it. */
@Immutable
data class AnkiDimens(val radius: Dp, val space: Dp, val spaceMedium: Dp, val spaceLarge: Dp, val controlHeight: Dp, val cardElevation: Dp)

@Immutable
data class AnkiTypography(val title: TextStyle, val body: TextStyle, val label: TextStyle)

fun ankiDimens(formFactor: AnkiFormFactor): AnkiDimens {
    val space = 8.dp
    return AnkiDimens(
        radius = if (formFactor == AnkiFormFactor.Desktop) 12.dp else 14.dp,
        space = space,
        spaceMedium = space * 2,
        spaceLarge = space * 3,
        controlHeight = if (formFactor == AnkiFormFactor.Desktop) 40.dp else 48.dp,
        cardElevation = 0.dp,
    )
}

fun ankiTypography(formFactor: AnkiFormFactor): AnkiTypography {
    val body = if (formFactor == AnkiFormFactor.Desktop) 14.sp else 15.sp
    val title = if (formFactor == AnkiFormFactor.Desktop) 22.sp else 23.sp
    return AnkiTypography(
        title = TextStyle(fontSize = title, fontWeight = FontWeight.SemiBold),
        body = TextStyle(fontSize = body, fontWeight = FontWeight.Normal),
        label = TextStyle(fontSize = body, fontWeight = FontWeight.Medium),
    )
}
