package io.github.ankidesk.ui.app

import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.webrtc.WebRtcEngine

internal expect fun createPlatformDatabase(): AnkiDatabase

internal expect fun createPlatformSessionStore(): SessionStore

internal expect fun isSystemChinese(): Boolean

internal expect fun createPlatformWebRtcEngine(): WebRtcEngine

internal expect fun createPlatformHostIntegration(): PlatformHostIntegration
