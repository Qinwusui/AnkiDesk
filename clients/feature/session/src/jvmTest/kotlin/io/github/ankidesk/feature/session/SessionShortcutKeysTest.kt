package io.github.ankidesk.feature.session

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class SessionShortcutKeysTest {
    private val sent = mutableListOf<SessionIntent>()
    private val keys = SessionShortcutKeys("live", sent::add)

    @Test
    fun oneChordForRepeatsAndImeDoesNotLeakShift() {
        keys.toggle(HID_COMMAND)
        repeat(2) { keys.onKey(HID_A, true) }
        keys.onKey(HID_A, false)
        keys.toggle(HID_COMMAND)
        keys.commit("A", true) { error("unsupported") }
        assertEquals<List<SessionIntent>>(
            List(2) { SessionKeyboardChord(setOf(HID_COMMAND), listOf(SessionKeyStroke(HID_A)), "live") },
            sent,
        )
        keys.commit("中A😀", true) { error("unsupported") }
        val text = sent.last() as SessionKeyboardCommit
        assertTrue(text.preferText)
        assertEquals("中A😀", text.text)
    }

    @Test
    fun rejectedChordAndFocusLossReleaseModifiers() {
        keys.toggle(HID_LEFT_SHIFT)
        var unsupported = false
        keys.commit("多字", true) { unsupported = true }
        assertTrue(unsupported && sent.isEmpty() && keys.latched.isEmpty())
        keys.toggle(HID_OPTION)
        keys.expanded = true
        keys.reset()
        assertTrue(!keys.expanded && keys.latched.isEmpty())
        keys.onKey(HID_A, true)
        assertEquals(SessionIntent.KeyHid(HID_A, true, "live"), sent.single())
    }
}
