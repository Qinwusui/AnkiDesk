package io.github.ankidesk.host.core

/** USB HID Keyboard/Keypad Usage Page (0x07) codes for cross-platform key injection. */
object UsbHidKeyMap {
    private const val HID_A = 0x04
    private const val HID_Z = 0x1D
    private const val HID_1 = 0x1E
    private const val HID_9 = 0x26
    private const val HID_F1 = 0x3A
    private const val HID_F12 = 0x45
    private const val HID_ESC = 0x29

    private val AWT_SPECIAL_TO_HID =
        mapOf(
            48 to 0x27,
            10 to 0x28,
            27 to HID_ESC,
            8 to 0x2A,
            9 to 0x2B,
            32 to 0x2C,
            45 to 0x2D,
            61 to 0x2E,
            91 to 0x2F,
            93 to 0x30,
            92 to 0x31,
            59 to 0x33,
            222 to 0x34,
            192 to 0x35,
            44 to 0x36,
            46 to 0x37,
            47 to 0x38,
            127 to 0x4C,
            36 to 0x4A,
            33 to 0x4B,
            35 to 0x4D,
            34 to 0x4E,
            39 to 0x4F,
            37 to 0x50,
            40 to 0x51,
            38 to 0x52,
            17 to 0xE0,
            16 to 0xE1,
            18 to 0xE2,
            157 to 0xE3, // AWT VK_META (macOS Command)
            524 to 0xE3,
        )

    private val HID_SPECIAL_TO_WIN_VK =
        mapOf(
            0x27 to ('0'.code to false),
            0x28 to (0x0D to false),
            HID_ESC to (0x1B to false),
            0x2A to (0x08 to false),
            0x2B to (0x09 to false),
            0x2C to (0x20 to false),
            0x2D to (0xBD to false),
            0x2E to (0xBB to false),
            0x2F to (0xDB to false),
            0x30 to (0xDD to false),
            0x31 to (0xDC to false),
            0x33 to (0xBA to false),
            0x34 to (0xDE to false),
            0x35 to (0xC0 to false),
            0x36 to (0xBC to false),
            0x37 to (0xBE to false),
            0x38 to (0xBF to false),
            0x4A to (0x24 to true),
            0x4B to (0x21 to true),
            0x4C to (0x2E to true),
            0x4D to (0x23 to true),
            0x4E to (0x22 to true),
            0x4F to (0x27 to true),
            0x50 to (0x25 to true),
            0x51 to (0x28 to true),
            0x52 to (0x26 to true),
            0xE0 to (0xA2 to false),
            0xE1 to (0xA0 to false),
            0xE2 to (0xA4 to false),
            0xE3 to (0x5B to true),
            0xE4 to (0xA3 to true),
            0xE5 to (0xA1 to false),
            0xE6 to (0xA5 to true),
        )

    /** Converts a JVM AWT VK_* code (same numeric values used by Compose Desktop Key.nativeKeyCode) to USB HID usage. */
    fun fromAwtKeyCode(vk: Int): Int? =
        when (vk) {
            in 'A'.code..'Z'.code -> HID_A + (vk - 'A'.code)
            in '1'.code..'9'.code -> HID_1 + (vk - '1'.code)
            in 112..123 -> HID_F1 + (vk - 112)
            else -> AWT_SPECIAL_TO_HID[vk]
        }

    /** Converts a USB HID keyboard usage ID to a Windows Virtual-Key (VK_*) code plus extended-key flag. */
    fun toWindowsVk(hid: Int): Pair<Int, Boolean>? =
        when (hid) {
            in HID_A..HID_Z -> (('A'.code + (hid - HID_A)) to false)
            in HID_1..HID_9 -> (('1'.code + (hid - HID_1)) to false)
            in HID_F1..HID_F12 -> ((0x70 + (hid - HID_F1)) to false)
            else -> HID_SPECIAL_TO_WIN_VK[hid]
        }

    fun isAndroidBackKey(hid: Int): Boolean = hid == HID_ESC
}
