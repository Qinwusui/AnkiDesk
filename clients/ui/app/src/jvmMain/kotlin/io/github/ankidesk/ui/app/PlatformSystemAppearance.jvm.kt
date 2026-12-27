// Mobile unit-test host only. Desktop entry points live in native/.
package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable

@Composable
internal actual fun PlatformSystemAppearance(darkTheme: Boolean, remoteSession: Boolean) = Unit
