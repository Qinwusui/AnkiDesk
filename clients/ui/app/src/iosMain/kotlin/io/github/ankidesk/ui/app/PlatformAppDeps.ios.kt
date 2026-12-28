package io.github.ankidesk.ui.app

import platform.Foundation.NSLocale
import platform.Foundation.preferredLanguages
import io.github.ankidesk.data.IosKeychainSessionStore
import io.github.ankidesk.data.IosProxyStore
import io.github.ankidesk.data.ProxyStore
import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.createAnkiDatabase
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.WebRtcEngine

internal actual fun createPlatformDatabase(): AnkiDatabase = createAnkiDatabase()

internal actual fun createPlatformSessionStore(): SessionStore = IosKeychainSessionStore()

internal actual fun createPlatformProxyStore(): ProxyStore = IosProxyStore()

internal actual fun isSystemChinese(): Boolean {
    val first = NSLocale.preferredLanguages.firstOrNull() as? String ?: return false
    return first.lowercase().startsWith("zh")
}

internal lateinit var iosMedia: IosMedia

internal actual fun createPlatformWebRtcEngine(proxyProvider: () -> EffectiveProxy): WebRtcEngine = AppleRtc(iosMedia, proxyProvider)

internal actual fun createPlatformHostIntegration(): PlatformHostIntegration =
    PlatformHostIntegration(
        adapter =
            object : HostPlatformAdapter {
                override fun capabilities(): PeerCapabilities = PeerCapabilities()

                override fun isScreenCaptureReady(): Boolean = false

                override fun isInputReady(): Boolean = false

                override fun prepareHost(): Boolean = false

                override fun stopHost() = Unit

                override fun injectInput(command: RemoteInputCommand) = Unit
            },
        canHostLocally = false,
    )
