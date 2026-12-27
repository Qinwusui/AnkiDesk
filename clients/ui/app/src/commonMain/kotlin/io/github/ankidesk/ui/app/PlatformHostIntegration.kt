package io.github.ankidesk.ui.app

import io.github.ankidesk.host.core.HostPlatformAdapter

data class PlatformHostIntegration(
    val adapter: HostPlatformAdapter,
    val canHostLocally: Boolean,
    val onRequestScreenCapture: (() -> Unit)? = null,
    val onOpenAccessibilitySettings: (() -> Unit)? = null,
    val bindReadinessListener: (((() -> Unit)?) -> Unit)? = null,
)
