package io.github.ankidesk.feature.session

import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.key

// Compose for UIKit preserves UIKeyboardHIDUsage in Key.keyCode.
internal actual fun KeyEvent.toUsbHidUsage(): Int? = key.keyCode.toInt().takeIf { it in 4..231 }
