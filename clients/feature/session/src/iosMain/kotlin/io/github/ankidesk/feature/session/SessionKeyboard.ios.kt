package io.github.ankidesk.feature.session

import androidx.compose.runtime.Composable
import androidx.compose.ui.focus.FocusRequester

@Composable
internal actual fun sessionKeyboard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    restoreViewportFocus: () -> Unit,
    compactLandscape: Boolean,
    onSwitchToFullKeyboard: () -> Unit,
): SessionKeyboardButton? = dialogSessionKeyboard(state, strings, onIntent)

@Composable
internal actual fun SessionViewportKeyboard(
    focus: FocusRequester,
    state: SessionUiState,
    enabled: Boolean,
    onIntent: (SessionIntent) -> Unit,
) = SessionPhysicalKeyTarget(focus, state, enabled, onIntent)
