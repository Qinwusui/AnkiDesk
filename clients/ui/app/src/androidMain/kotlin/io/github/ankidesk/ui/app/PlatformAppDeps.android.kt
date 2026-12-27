package io.github.ankidesk.ui.app

import io.github.ankidesk.data.AndroidSessionStore
import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.createAnkiDatabase
import io.github.ankidesk.webrtc.AndroidWebRtcEngine
import io.github.ankidesk.webrtc.WebRtcEngine
import java.util.Locale

internal actual fun createPlatformDatabase(): AnkiDatabase = createAnkiDatabase(AndroidAppContext.requireContext())

internal actual fun createPlatformSessionStore(): SessionStore = AndroidSessionStore(AndroidAppContext.requireContext())

internal actual fun isSystemChinese(): Boolean = Locale.getDefault().language.equals("zh", ignoreCase = true)

internal actual fun createPlatformWebRtcEngine(): WebRtcEngine = AndroidWebRtcEngine(AndroidAppContext.requireContext())

internal actual fun createPlatformHostIntegration(): PlatformHostIntegration =
    PlatformHostIntegration(
        adapter = AndroidHostBridge.ensureAdapter(),
        canHostLocally = true,
        onRequestScreenCapture = AndroidHostBridge::triggerScreenCapturePrompt,
        onOpenAccessibilitySettings = AndroidHostBridge::triggerOpenAccessibilitySettings,
        bindReadinessListener = AndroidHostBridge::bindReadinessRefresher,
    )
