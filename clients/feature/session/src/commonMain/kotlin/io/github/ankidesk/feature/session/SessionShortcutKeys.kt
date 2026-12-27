package io.github.ankidesk.feature.session

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

internal const val HID_COMMAND = 0xE3
internal const val HID_CONTROL = 0xE0
internal const val HID_OPTION = 0xE2
internal val editingKeys = listOf(HID_A, 0x06, 0x19, 0x1B, 0x1D) // Select all, Copy, Paste, Cut, Undo
private val modifierKeys = 0xE0..0xE7

/** One-shot modifier selection belongs to a single remote session, never to the OS keyboard. */
internal class SessionShortcutKeys(private val sessionId: String, private val dispatch: (SessionIntent) -> Unit) {
    var latched by mutableStateOf(emptySet<Int>())
        private set
    var expanded by mutableStateOf(false)
    private val consumed = mutableSetOf<Int>()

    fun toggle(key: Int) {
        latched = if (key in latched) latched - key else latched + key
    }

    fun reset() {
        consumed.clear()
        latched = emptySet()
        expanded = false
    }

    fun chord(keys: List<SessionKeyStroke>, modifiers: Set<Int> = latched) {
        latched = emptySet()
        dispatch(SessionKeyboardChord(modifiers, keys, sessionId))
    }

    fun onKey(usage: Int, down: Boolean) {
        when {
            usage in consumed -> {
                if (!down) consumed.remove(usage)
            }

            down && latched.isNotEmpty() && usage !in modifierKeys -> {
                consumed.add(usage)
                chord(listOf(SessionKeyStroke(usage)))
            }

            else -> {
                dispatch(SessionIntent.KeyHid(usage, down, sessionId))
            }
        }
    }

    fun onStrokes(keys: List<SessionKeyStroke>) {
        if (latched.isEmpty()) dispatch(SessionKeyboardStrokes(keys, sessionId)) else chord(keys)
    }

    fun commit(text: String, preferText: Boolean, unsupported: () -> Unit) {
        if (latched.isEmpty()) {
            dispatch(SessionKeyboardCommit(text, sessionId, preferText))
        } else {
            // Ignore IME auto-capitalization. Shift is explicitly selected on the strip.
            val stroke = sessionKeyStrokes(text.lowercase())?.singleOrNull()
            if (stroke == null) {
                latched = emptySet()
                unsupported()
            } else {
                chord(listOf(stroke))
            }
        }
    }
}
