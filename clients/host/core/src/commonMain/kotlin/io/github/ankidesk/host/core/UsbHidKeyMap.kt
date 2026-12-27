package io.github.ankidesk.host.core

/** Android translates keyboard Escape (HID usage 0x29) to the system Back action. */
object UsbHidKeyMap {
    fun isAndroidBackKey(hid: Int): Boolean = hid == 0x29
}
