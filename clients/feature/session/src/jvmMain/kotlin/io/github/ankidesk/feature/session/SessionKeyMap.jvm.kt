package io.github.ankidesk.feature.session

import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.nativeKeyCode
import io.github.ankidesk.host.core.UsbHidKeyMap

internal actual fun KeyEvent.toUsbHidUsage(): Int? = UsbHidKeyMap.fromAwtKeyCode(key.nativeKeyCode)
