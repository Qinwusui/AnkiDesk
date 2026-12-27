package io.github.ankidesk.host.android

import android.accessibilityservice.InputMethod
import android.os.SystemClock
import android.view.KeyCharacterMap
import android.view.KeyEvent as K

/** Main-thread ownership is scoped to the active accessibility editor connection. */
internal class AndroidEditorKeys {
    private val held = linkedMapOf<Int, Long>()

    fun send(connection: InputMethod.AccessibilityInputConnection, usage: Int, down: Boolean) {
        val code = androidCode(usage) ?: return
        val now = SystemClock.uptimeMillis()
        val before = held.keys.fold(0) { mask, key -> mask or modifierState(key) }
        val started = if (down) held.getOrPut(code) { now } else held.remove(code) ?: return
        val after = held.keys.fold(0) { mask, key -> mask or modifierState(key) }
        connection.sendKeyEvent(
            K(
                started,
                now,
                if (down) K.ACTION_DOWN else K.ACTION_UP,
                code,
                0,
                K.normalizeMetaState(before or after),
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                0,
                K.FLAG_SOFT_KEYBOARD,
            ),
        )
    }

    fun release(connection: InputMethod.AccessibilityInputConnection?) {
        try {
            if (connection != null) {
                held.keys.toList().asReversed().forEach { code ->
                    val now = SystemClock.uptimeMillis()
                    connection.sendKeyEvent(K(held.getValue(code), now, K.ACTION_UP, code, 0))
                }
            }
        } finally {
            held.clear()
        }
    }
}

private fun modifierState(code: Int): Int =
    when (code) {
        K.KEYCODE_CTRL_LEFT -> K.META_CTRL_LEFT_ON
        K.KEYCODE_CTRL_RIGHT -> K.META_CTRL_RIGHT_ON
        K.KEYCODE_SHIFT_LEFT -> K.META_SHIFT_LEFT_ON
        K.KEYCODE_SHIFT_RIGHT -> K.META_SHIFT_RIGHT_ON
        K.KEYCODE_ALT_LEFT -> K.META_ALT_LEFT_ON
        K.KEYCODE_ALT_RIGHT -> K.META_ALT_RIGHT_ON
        K.KEYCODE_META_LEFT -> K.META_META_LEFT_ON
        K.KEYCODE_META_RIGHT -> K.META_META_RIGHT_ON
        else -> 0
    }

private val androidSpecial =
    mapOf(
        0x27 to K.KEYCODE_0,
        0x28 to K.KEYCODE_ENTER,
        0x29 to K.KEYCODE_ESCAPE,
        0x2A to K.KEYCODE_DEL,
        0x2B to K.KEYCODE_TAB,
        0x2C to K.KEYCODE_SPACE,
        0x2D to K.KEYCODE_MINUS,
        0x2E to K.KEYCODE_EQUALS,
        0x2F to K.KEYCODE_LEFT_BRACKET,
        0x30 to K.KEYCODE_RIGHT_BRACKET,
        0x31 to K.KEYCODE_BACKSLASH,
        0x33 to K.KEYCODE_SEMICOLON,
        0x34 to K.KEYCODE_APOSTROPHE,
        0x35 to K.KEYCODE_GRAVE,
        0x36 to K.KEYCODE_COMMA,
        0x37 to K.KEYCODE_PERIOD,
        0x38 to K.KEYCODE_SLASH,
        0x4A to K.KEYCODE_MOVE_HOME,
        0x4B to K.KEYCODE_PAGE_UP,
        0x4C to K.KEYCODE_FORWARD_DEL,
        0x4D to K.KEYCODE_MOVE_END,
        0x4E to K.KEYCODE_PAGE_DOWN,
        0x4F to K.KEYCODE_DPAD_RIGHT,
        0x50 to K.KEYCODE_DPAD_LEFT,
        0x51 to K.KEYCODE_DPAD_DOWN,
        0x52 to K.KEYCODE_DPAD_UP,
        0xE0 to K.KEYCODE_CTRL_LEFT,
        0xE1 to K.KEYCODE_SHIFT_LEFT,
        0xE2 to K.KEYCODE_ALT_LEFT,
        0xE3 to K.KEYCODE_META_LEFT,
        0xE4 to K.KEYCODE_CTRL_RIGHT,
        0xE5 to K.KEYCODE_SHIFT_RIGHT,
        0xE6 to K.KEYCODE_ALT_RIGHT,
        0xE7 to K.KEYCODE_META_RIGHT,
    )

private fun androidCode(usage: Int): Int? =
    when (usage) {
        in 0x04..0x1D -> K.KEYCODE_A + usage - 0x04
        in 0x1E..0x26 -> K.KEYCODE_1 + usage - 0x1E
        in 0x3A..0x45 -> K.KEYCODE_F1 + usage - 0x3A
        else -> androidSpecial[usage]
    }
