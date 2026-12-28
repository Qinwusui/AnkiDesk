package io.github.ankidesk.domain.session

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.StateFlow

enum class SignalingSdpType {
    Offer,
    Answer,
}

enum class SignalingRejectReason {
    Unspecified,
    Busy,
    LockedOut,
    Declined,
}

enum class SignalingEndReason {
    Unspecified,
    PeerClosed,
    Rejected,
    TargetOffline,
    Timeout,
    NotAuthorized,
    HostBusy,
    CodeDisabled,
    RelayDenied,
}

enum class SignalingKickReason {
    Unspecified,
    DeviceRevoked,
    Replaced,
    TokenExpired,
}

sealed interface SignalingEvent {
    data class Kicked(val reason: SignalingKickReason) : SignalingEvent

    data class IncomingConnect(val sessionId: String, val controllerDeviceId: String, val transferRoute: Int = 0) : SignalingEvent

    data class SessionReady(
        val sessionId: String,
        val iceServers: List<IceServerConfig>,
        val accountCredential: AccountSessionCredential? = null,
        val transferRoute: Int = 0,
        val peerDeviceId: String = "",
        val peerDeviceName: String = "",
        val peerPlatform: String = "",
        val canRequestRelay: Boolean = false,
        val relayGrant: RelayUpdate? = null,
    ) : SignalingEvent

    data class RemoteSdp(val sessionId: String, val type: SignalingSdpType, val sdp: String) : SignalingEvent

    data class RemoteIce(val sessionId: String, val candidate: String, val sdpMid: String, val sdpMLineIndex: Int) : SignalingEvent

    data class SessionEnded(val sessionId: String, val reason: SignalingEndReason) : SignalingEvent
}

/** A short-lived signaling credential; never expose its bytes through logs or state diagnostics. */
class AccountSessionCredential(val bytes: ByteArray)

interface SignalingService {
    val connected: StateFlow<Boolean>
    val events: Flow<SignalingEvent>
    val terminalKick: StateFlow<SignalingKickReason?> get() = NO_TERMINAL_KICK

    /** Call only after a new account authentication, never to retry an existing connection. */
    fun onAccountAuthenticated() = Unit

    fun start()

    fun stop()

    suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String)

    suspend fun requestFileTransfer(sessionId: String, targetDeviceId: String, route: Int): Unit = error("File signaling unavailable")

    suspend fun requestFileTransferByCode(sessionId: String, connectCode: String, route: Int): Unit =
        error("File signaling by connect code unavailable")

    suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String) = sendConnectRequest(sessionId, targetDeviceId)

    suspend fun requestConnectionByCode(sessionId: String, connectCode: String): Unit =
        error("Connect code signaling unavailable")

    suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String, preferRelay: Boolean) {
        check(!preferRelay) { "Relay signaling unavailable" }
        requestConnectionWithAccountAuth(sessionId, targetDeviceId)
    }

    suspend fun requestConnectionByCode(sessionId: String, connectCode: String, preferRelay: Boolean) {
        check(!preferRelay) { "Relay signaling unavailable" }
        requestConnectionByCode(sessionId, connectCode)
    }

    suspend fun sendRelayRequest(sessionId: String, sequence: Long, action: RelayAction, grantId: String): Unit =
        error("Relay signaling unavailable")

    suspend fun sendConnectResponse(
        sessionId: String,
        accepted: Boolean,
        rejectReason: SignalingRejectReason = SignalingRejectReason.Unspecified,
    )

    suspend fun acceptConnectionWithAccountAuth(sessionId: String) = sendConnectResponse(sessionId, accepted = true)

    suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String)

    suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int)

    suspend fun sendSessionEnd(sessionId: String)

    suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int)
}

private val NO_TERMINAL_KICK: StateFlow<SignalingKickReason?> = kotlinx.coroutines.flow.MutableStateFlow(null)
