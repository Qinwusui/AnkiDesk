package io.github.ankidesk.feature.session

import androidx.compose.ui.input.key.KeyEvent

internal expect fun KeyEvent.toUsbHidUsage(): Int?
