package io.github.ankidesk.ui.app

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import platform.Foundation.NSLocale
import platform.Foundation.preferredLanguages
import io.github.ankidesk.data.IosKeychainSessionStore
import io.github.ankidesk.data.SessionStore
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.createAnkiDatabase
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.LocalVideoTrackHandle
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.WebRtcEngine

internal actual fun createPlatformDatabase(): AnkiDatabase = createAnkiDatabase()

internal actual fun createPlatformSessionStore(): SessionStore = IosKeychainSessionStore()

internal actual fun isSystemChinese(): Boolean {
    val first = NSLocale.preferredLanguages.firstOrNull() as? String ?: return false
    return first.lowercase().startsWith("zh")
}

internal actual fun createPlatformWebRtcEngine(): WebRtcEngine =
    object : WebRtcEngine {
        override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
            object : AnkiPeerConnection {
                override val events: Flow<PeerEvent> = MutableStateFlow(PeerEvent.ConnectionStatus(PeerConnectionStatus.New))
                override val localFingerprint: String? = null
                override val remoteFingerprint: String? = null

                override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel =
                    error("iOS WebRTC host/controller paused")

                override suspend fun createOffer(): String = error("iOS paused")

                override suspend fun createAnswer(): String = error("iOS paused")

                override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) = Unit

                override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) = Unit

                override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

                override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle? = null

                override fun close() = Unit
            }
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

                override fun injectInput(command: RemoteInputCommand) = Unit
            },
        canHostLocally = false,
    )
