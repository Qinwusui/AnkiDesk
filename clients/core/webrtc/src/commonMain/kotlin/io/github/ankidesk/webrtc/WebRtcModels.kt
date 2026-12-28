package io.github.ankidesk.webrtc

import kotlinx.coroutines.flow.Flow
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingSdpType

enum class PeerConnectionStatus {
    New,
    Connecting,
    Connected,
    Disconnected,
    Failed,
    Closed,
}

interface AnkiDataChannel {
    val label: String
    val incoming: Flow<ByteArray>
    val bufferedBytes: Long get() = 0L
    val isOpen: Boolean

    fun send(data: ByteArray): Boolean

    fun close()
}

interface LocalVideoTrackHandle {
    fun dispose()
}

interface RemoteVideoSink {
    val decodedFrames: Int get() = 0

    fun release()
}

sealed interface PeerEvent {
    data class DataChannelOpened(val channel: AnkiDataChannel) : PeerEvent

    data class DataChannelStopped(val label: String) : PeerEvent

    data class RemoteVideoTrack(val sink: RemoteVideoSink, val mid: String? = null) : PeerEvent

    data class ConnectionStatus(val status: PeerConnectionStatus, val usingRelay: Boolean = false, val negotiatedCodec: String = "") :
        PeerEvent

    data class IceCandidateDiscovered(val candidate: String, val sdpMid: String, val sdpMLineIndex: Int) : PeerEvent
}

interface AnkiPeerConnection {
    val events: Flow<PeerEvent>
    val localFingerprint: String?
    val remoteFingerprint: String?

    fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int? = null): AnkiDataChannel

    suspend fun createOffer(): String

    suspend fun createAnswer(): String

    suspend fun setLocalDescription(type: SignalingSdpType, sdp: String)

    suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String)

    fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int)

    fun attachScreenVideoTrack(fps: Int = 30): LocalVideoTrackHandle?

    /**
     * Installs replacement TURN credentials and requests ICE restart for the next offer.
     * The session owner must renegotiate SDP and verify the selected path; true only
     * acknowledges native configuration, not replacement of an existing allocation.
     * False requires rebuilding or stopping the relay connection.
     */
    suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean = false

    suspend fun roundTripTimeMillis(): Int? = null

    fun close()
}

interface WebRtcEngine {
    fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection

    fun dispose() = Unit
}

private const val FINGERPRINT_PREFIX = "a=fingerprint:sha-256 "

fun extractSha256Fingerprint(sdp: String?): String? {
    val line =
        sdp
            ?.lineSequence()
            ?.map { it.trim() }
            ?.firstOrNull { it.startsWith(FINGERPRINT_PREFIX, ignoreCase = true) }
            ?: return null
    return line
        .substring(FINGERPRINT_PREFIX.length)
        .trim()
        .lowercase()
        .takeIf { it.isNotEmpty() }
}
