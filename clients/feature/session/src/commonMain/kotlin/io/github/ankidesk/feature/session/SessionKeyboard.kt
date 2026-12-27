package io.github.ankidesk.feature.session

import androidx.compose.foundation.focusable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

internal data class SessionKeyboardButton(
    val label: String,
    val selected: Boolean = false,
    val extras: (@Composable () -> Unit)? = null,
    val barCollapsed: Boolean = false,
    val onExpandBar: (() -> Unit)? = null,
    val onClick: () -> Unit,
)

@Composable
internal expect fun sessionKeyboard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    restoreViewportFocus: () -> Unit,
    compactLandscape: Boolean = false,
    onSwitchToFullKeyboard: () -> Unit = {},
): SessionKeyboardButton?

@Composable
internal fun Modifier.repeatingClickable(
    enabled: Boolean = true,
    initialDelayMs: Long = 380L,
    repeatDelayMs: Long = 55L,
    onPress: () -> Unit,
): Modifier {
    val latestOnPress by rememberUpdatedState(onPress)
    return this
        .semantics {
            role = Role.Button
            if (enabled) {
                onClick {
                    latestOnPress()
                    true
                }
            }
        }.pointerInput(enabled, initialDelayMs, repeatDelayMs) {
            if (!enabled) return@pointerInput
            coroutineScope {
                awaitEachGesture {
                    val down = awaitFirstDown()
                    down.consume()
                    latestOnPress()
                    val repeatJob =
                        launch {
                            delay(initialDelayMs)
                            while (true) {
                                latestOnPress()
                                delay(repeatDelayMs)
                            }
                        }
                    try {
                        waitForUpOrCancellation()
                    } finally {
                        repeatJob.cancel()
                    }
                }
            }
        }
}

@Composable
internal fun dialogSessionKeyboard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
): SessionKeyboardButton {
    SessionTextInputDialog(state.textDialogVisible, strings, onIntent)
    return SessionKeyboardButton(strings.textInputButton) { onIntent(SessionIntent.SetTextDialogVisible(true)) }
}

internal const val HID_A = 0x04
internal const val HID_1 = 0x1E
internal const val HID_0 = 0x27
internal const val HID_TAB = 0x2B
internal const val HID_SPACE = 0x2C
internal const val HID_LEFT_SHIFT = 0xE1
internal const val HID_RIGHT_SHIFT = 0xE5
internal const val HID_ENTER = 0x28
internal const val HID_BACKSPACE = 0x2A
internal const val HID_HOME = 0x4A
internal const val HID_PAGE_UP = 0x4B
internal const val HID_DELETE = 0x4C
internal const val HID_END = 0x4D
internal const val HID_PAGE_DOWN = 0x4E
internal const val MAX_KEYBOARD_STROKES = 256
internal const val MAX_KEYBOARD_COMMIT_LENGTH = 4_096

internal data class SessionKeyStroke(val usage: Int, val shift: Boolean = false)

private const val HID_MINUS = 0x2D
private const val HID_SEMICOLON = 0x33

private const val PUNCTUATION = "-=[]\\;'`,./"
private const val SHIFT_PUNCTUATION = "_+{}|:\"~<>?"
private const val SHIFT_DIGITS = "!@#$%^&*()"

/** Committed text can become physical key presses only for characters available on a US keyboard. */
internal fun sessionKeyStrokes(text: CharSequence): List<SessionKeyStroke>? {
    if (text.length > MAX_KEYBOARD_STROKES) return null
    val strokes = text.mapNotNull(::keyStroke)
    return strokes.takeIf { it.size == text.length }
}

private fun keyStroke(c: Char): SessionKeyStroke? =
    when (c) {
        in 'a'..'z' -> SessionKeyStroke(HID_A + (c - 'a'))
        in 'A'..'Z' -> SessionKeyStroke(HID_A + (c - 'A'), shift = true)
        in '1'..'9' -> SessionKeyStroke(HID_1 + (c - '1'))
        '0' -> SessionKeyStroke(HID_0)
        '\n', '\r' -> SessionKeyStroke(HID_ENTER)
        '\t' -> SessionKeyStroke(HID_TAB)
        ' ' -> SessionKeyStroke(HID_SPACE)
        in SHIFT_DIGITS -> SessionKeyStroke(HID_1 + SHIFT_DIGITS.indexOf(c), shift = true)
        in PUNCTUATION -> SessionKeyStroke(punctuationUsage(PUNCTUATION.indexOf(c)))
        in SHIFT_PUNCTUATION -> SessionKeyStroke(punctuationUsage(SHIFT_PUNCTUATION.indexOf(c)), shift = true)
        else -> null
    }

// Skip 0x32, which is the non-US #/~ key.
private fun punctuationUsage(index: Int): Int =
    if (index <
        NON_US_KEY_INDEX
    ) {
        HID_MINUS + index
    } else {
        HID_SEMICOLON + (index - NON_US_KEY_INDEX)
    }

private const val NON_US_KEY_INDEX = 5

@Composable
internal expect fun SessionViewportKeyboard(
    focus: FocusRequester,
    state: SessionUiState,
    enabled: Boolean,
    onIntent: (SessionIntent) -> Unit,
)

@Composable
internal fun SessionPhysicalKeyTarget(focus: FocusRequester, state: SessionUiState, enabled: Boolean, onIntent: (SessionIntent) -> Unit) {
    Box(
        Modifier
            .size(1.dp)
            .focusRequester(focus)
            .onFocusChanged { if (!it.hasFocus) onIntent(SessionIntent.ReleaseInputs) }
            .onPreviewKeyEvent { enabled && handlePhysicalKey(it, state, onIntent) }
            .focusable(),
    )
}
