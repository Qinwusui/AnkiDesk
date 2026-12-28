package io.github.ankidesk.ui.app

import io.github.ankidesk.data.ProxyStore
import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.createAnkiDatabase
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.webrtc.WebRtcEngine

internal expect fun createPlatformDatabase(): AnkiDatabase

internal expect fun createPlatformSessionStore(): SessionStore

internal expect fun createPlatformProxyStore(): ProxyStore

internal expect fun isSystemChinese(): Boolean

internal expect fun createPlatformWebRtcEngine(proxyProvider: () -> EffectiveProxy = { EffectiveProxy() }): WebRtcEngine

internal expect fun createPlatformHostIntegration(): PlatformHostIntegration
