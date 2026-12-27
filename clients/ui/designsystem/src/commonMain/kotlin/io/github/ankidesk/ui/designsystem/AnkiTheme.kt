package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf

private val LocalAnkiColors = staticCompositionLocalOf { LightAnkiColors }
private val LocalAnkiDimens = staticCompositionLocalOf { ankiDimens(AnkiFormFactor.Desktop) }
private val LocalAnkiTypography = staticCompositionLocalOf { ankiTypography(AnkiFormFactor.Desktop) }

/** Provides the design tokens. Follows the system light or dark setting unless told otherwise. */
@Composable
fun AnkiTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    formFactor: AnkiFormFactor = platformFormFactor,
    content: @Composable () -> Unit,
) {
    val dimens = remember(formFactor) { ankiDimens(formFactor) }
    val typography = remember(formFactor) { ankiTypography(formFactor) }
    CompositionLocalProvider(
        LocalAnkiColors provides if (darkTheme) DarkAnkiColors else LightAnkiColors,
        LocalAnkiDimens provides dimens,
        LocalAnkiTypography provides typography,
        content = content,
    )
}

object AnkiTheme {
    val colors: AnkiColors
        @Composable @ReadOnlyComposable
        get() = LocalAnkiColors.current
    val dimens: AnkiDimens
        @Composable @ReadOnlyComposable
        get() = LocalAnkiDimens.current
    val typography: AnkiTypography
        @Composable @ReadOnlyComposable
        get() = LocalAnkiTypography.current
}
