package io.github.ankidesk.feature.session

import androidx.compose.foundation.layout.size
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isAltPressed
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.isMetaPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.key.utf16CodePoint
import androidx.compose.ui.semantics.hideFromAccessibility
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp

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
) {
    val sessionId = state.remote.sessionId
    if (sessionId == null || !state.remote.capabilities.textInput) {
        SessionPhysicalKeyTarget(focus, state, enabled, onIntent)
        return
    }
    val textField = remember { TextFieldState() }
    var focused by remember { mutableStateOf(false) }
    val held = remember { mutableSetOf<Int>() }

    fun sendCommitted() {
        // Let the OS own preedit and candidate selection. Only send finalized text.
        if (textField.composition != null || textField.text.isEmpty()) return
        val text = textField.text.toString()
        textField.clear()
        onIntent(SessionKeyboardCommit(text, sessionId, preferText = true))
    }
    LaunchedEffect(enabled, focused) {
        if (enabled && focused) {
            snapshotFlow { textField.text to textField.composition }.collect { sendCommitted() }
        } else {
            textField.clear()
            held.clear()
        }
    }
    BasicTextField(
        state = textField,
        modifier =
            Modifier
                .size(1.dp)
                .alpha(0f)
                .semantics { hideFromAccessibility() }
                .focusRequester(focus)
                .onFocusChanged {
                    if (focused && !it.isFocused) {
                        textField.clear()
                        held.clear()
                        onIntent(SessionIntent.ReleaseInputs)
                    }
                    focused = it.isFocused
                }.onPreviewKeyEvent { event ->
                    enabled &&
                        forwardDesktopKey(event, state, textField.composition != null, held) {
                            // Keep a finalized character ahead of a subsequent physical Backspace or shortcut.
                            sendCommitted()
                            onIntent(it)
                        }
                },
    )
}

private fun TextFieldState.clear() {
    if (text.isNotEmpty()) edit { replace(0, length, "") }
}

private fun forwardDesktopKey(
    event: KeyEvent,
    state: SessionUiState,
    composing: Boolean,
    held: MutableSet<Int>,
    send: (SessionIntent) -> Unit,
): Boolean {
    val usage = event.toUsbHidUsage() ?: return false
    return when (event.type) {
        KeyEventType.KeyDown -> {
            // Let AWT/Compose process printable keys, dead keys and composition into Unicode.
            val localEditing = composing && event.key in IME_EDITING_KEYS
            val routeAsKey = usage in held || !(localEditing || usesDesktopTextInput(event, usage))
            val handled = routeAsKey && handlePhysicalKey(event, state, send)
            if (handled) held.add(usage)
            handled
        }

        KeyEventType.KeyUp -> {
            held.remove(usage) && handlePhysicalKey(event, state, send)
        }

        else -> {
            false
        }
    }
}

private fun usesDesktopTextInput(event: KeyEvent, usage: Int): Boolean {
    if (event.isCtrlPressed || event.isAltPressed || event.isMetaPressed) return false
    // HID letters, digits, space and the main punctuation block may have no keyChar during IME input.
    val character = event.utf16CodePoint.toChar()
    val printable = character != '\uFFFF' && !character.isISOControl()
    return printable || usage in HID_ALPHANUMERIC || usage in HID_SPACE_AND_PUNCTUATION
}

private val HID_ALPHANUMERIC = 0x04..0x27
private val HID_SPACE_AND_PUNCTUATION = 0x2C..0x38

private val IME_EDITING_KEYS =
    setOf(Key.Enter, Key.Escape, Key.Backspace, Key.Delete, Key.DirectionUp, Key.DirectionDown, Key.DirectionLeft, Key.DirectionRight)
