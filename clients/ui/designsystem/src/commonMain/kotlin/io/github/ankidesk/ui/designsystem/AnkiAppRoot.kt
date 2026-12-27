package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import com.composeunstyled.DialogHost
import com.composeunstyled.FocusVisibilityProvider

/**
 * Root of everything drawn in one window. Provides the theme, tells keyboard focus from pointer
 * focus so that focus rings show only for the keyboard, and hosts dialogs.
 */
@Composable
fun AnkiAppRoot(
    darkTheme: Boolean = isSystemInDarkTheme(),
    formFactor: AnkiFormFactor = platformFormFactor,
    content: @Composable () -> Unit,
) {
    AnkiTheme(darkTheme = darkTheme, formFactor = formFactor) {
        FocusVisibilityProvider(Modifier.fillMaxSize()) {
            DialogHost(Modifier.fillMaxSize(), content)
        }
    }
}
