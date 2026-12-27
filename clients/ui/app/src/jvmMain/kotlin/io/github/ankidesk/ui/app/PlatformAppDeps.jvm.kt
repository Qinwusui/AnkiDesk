package io.github.ankidesk.ui.app

import io.github.ankidesk.data.JvmFileSessionStore
import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.createAnkiDatabase
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.WebRtcEngine
import java.io.File
import java.util.Locale

internal fun resolveJvmDataDir(): File {
    val override = System.getProperty("ankidesk.data.dir")?.trim()?.takeIf { it.isNotEmpty() }
    return if (override != null) File(override) else File(System.getProperty("user.home"), ".ankidesk")
}

internal actual fun createPlatformDatabase(): AnkiDatabase = createAnkiDatabase(File(resolveJvmDataDir(), "ankidesk.db"))

internal actual fun createPlatformSessionStore(): SessionStore = JvmFileSessionStore(File(resolveJvmDataDir(), "client-session.json"))

internal actual fun isSystemChinese(): Boolean = Locale.getDefault().language.equals("zh", ignoreCase = true)

// The JVM target exercises shared mobile code in local tests. It cannot
// open a peer, read the desktop, or grant control of the test host.
internal actual fun createPlatformWebRtcEngine(): WebRtcEngine =
    object : WebRtcEngine {
        override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
            error("Use a test transport for shared mobile tests")
    }

internal actual fun createPlatformHostIntegration(): PlatformHostIntegration =
    PlatformHostIntegration(
        adapter =
            object : HostPlatformAdapter {
                override fun capabilities(): PeerCapabilities = PeerCapabilities()

                override fun isScreenCaptureReady(): Boolean = false

                override fun isInputReady(): Boolean = false

                override fun prepareHost(): Boolean = false

                override fun stopHost() = Unit

                override fun injectInput(command: RemoteInputCommand): Unit = error("No test-host input")
            },
        canHostLocally = false,
    )
