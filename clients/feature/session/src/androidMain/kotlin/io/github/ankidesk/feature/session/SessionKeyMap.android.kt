package io.github.ankidesk.feature.session

import androidx.compose.ui.input.key.KeyEvent
import android.view.KeyEvent as AndroidKey

private const val HID_F1 = 0x3A

// Values are standard USB HID keyboard usages.
private val androidSpecialKeys =
    mapOf(
        AndroidKey.KEYCODE_0 to 0x27,
        AndroidKey.KEYCODE_ENTER to HID_ENTER,
        AndroidKey.KEYCODE_NUMPAD_ENTER to HID_ENTER,
        AndroidKey.KEYCODE_ESCAPE to 0x29,
        AndroidKey.KEYCODE_DEL to HID_BACKSPACE,
        AndroidKey.KEYCODE_TAB to 0x2B,
        AndroidKey.KEYCODE_SPACE to 0x2C,
        AndroidKey.KEYCODE_MINUS to 0x2D,
        AndroidKey.KEYCODE_EQUALS to 0x2E,
        AndroidKey.KEYCODE_LEFT_BRACKET to 0x2F,
        AndroidKey.KEYCODE_RIGHT_BRACKET to 0x30,
        AndroidKey.KEYCODE_BACKSLASH to 0x31,
        AndroidKey.KEYCODE_SEMICOLON to 0x33,
        AndroidKey.KEYCODE_APOSTROPHE to 0x34,
        AndroidKey.KEYCODE_GRAVE to 0x35,
        AndroidKey.KEYCODE_COMMA to 0x36,
        AndroidKey.KEYCODE_PERIOD to 0x37,
        AndroidKey.KEYCODE_SLASH to 0x38,
        AndroidKey.KEYCODE_MOVE_HOME to 0x4A,
        AndroidKey.KEYCODE_PAGE_UP to 0x4B,
        AndroidKey.KEYCODE_FORWARD_DEL to HID_DELETE,
        AndroidKey.KEYCODE_MOVE_END to 0x4D,
        AndroidKey.KEYCODE_PAGE_DOWN to 0x4E,
        AndroidKey.KEYCODE_DPAD_RIGHT to 0x4F,
        AndroidKey.KEYCODE_DPAD_LEFT to 0x50,
        AndroidKey.KEYCODE_DPAD_DOWN to 0x51,
        AndroidKey.KEYCODE_DPAD_UP to 0x52,
        AndroidKey.KEYCODE_CAPS_LOCK to 0x39,
        AndroidKey.KEYCODE_SYSRQ to 0x46,
        AndroidKey.KEYCODE_INSERT to 0x49,
        AndroidKey.KEYCODE_NUM_LOCK to 0x53,
        AndroidKey.KEYCODE_NUMPAD_DIVIDE to 0x54,
        AndroidKey.KEYCODE_NUMPAD_MULTIPLY to 0x55,
        AndroidKey.KEYCODE_NUMPAD_SUBTRACT to 0x56,
        AndroidKey.KEYCODE_NUMPAD_ADD to 0x57,
        AndroidKey.KEYCODE_NUMPAD_1 to 0x59,
        AndroidKey.KEYCODE_NUMPAD_2 to 0x5A,
        AndroidKey.KEYCODE_NUMPAD_3 to 0x5B,
        AndroidKey.KEYCODE_NUMPAD_4 to 0x5C,
        AndroidKey.KEYCODE_NUMPAD_5 to 0x5D,
        AndroidKey.KEYCODE_NUMPAD_6 to 0x5E,
        AndroidKey.KEYCODE_NUMPAD_7 to 0x5F,
        AndroidKey.KEYCODE_NUMPAD_8 to 0x60,
        AndroidKey.KEYCODE_NUMPAD_9 to 0x61,
        AndroidKey.KEYCODE_NUMPAD_0 to 0x62,
        AndroidKey.KEYCODE_NUMPAD_DOT to 0x63,
        AndroidKey.KEYCODE_CTRL_LEFT to 0xE0,
        AndroidKey.KEYCODE_SHIFT_LEFT to HID_LEFT_SHIFT,
        AndroidKey.KEYCODE_ALT_LEFT to 0xE2,
        AndroidKey.KEYCODE_META_LEFT to 0xE3,
        AndroidKey.KEYCODE_CTRL_RIGHT to 0xE4,
        AndroidKey.KEYCODE_SHIFT_RIGHT to HID_RIGHT_SHIFT,
        AndroidKey.KEYCODE_ALT_RIGHT to 0xE6,
        AndroidKey.KEYCODE_META_RIGHT to 0xE7,
    )

internal actual fun KeyEvent.toUsbHidUsage(): Int? = androidKeyUsage(nativeKeyEvent.keyCode)

internal fun androidKeyUsage(code: Int): Int? =
    when (code) {
        in AndroidKey.KEYCODE_A..AndroidKey.KEYCODE_Z -> HID_A + code - AndroidKey.KEYCODE_A
        in AndroidKey.KEYCODE_1..AndroidKey.KEYCODE_9 -> HID_1 + code - AndroidKey.KEYCODE_1
        in AndroidKey.KEYCODE_F1..AndroidKey.KEYCODE_F12 -> HID_F1 + code - AndroidKey.KEYCODE_F1
        else -> androidSpecialKeys[code]
    }
