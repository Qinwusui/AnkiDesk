package io.github.ankidesk.ui.app

import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService

internal class LifecycleSignaling(kick: SignalingKickReason? = null) : SignalingService {
    override val connected = MutableStateFlow(false)
    override val events = MutableSharedFlow<SignalingEvent>()
    override val terminalKick = MutableStateFlow(kick)
    val operations = mutableListOf<String>()
    var authentications = 0

    override fun onAccountAuthenticated() {
        terminalKick.value = null
        authentications++
        operations += "authenticated"
    }

    override fun start() {
        operations += if (terminalKick.value == null) "start" else "blocked"
        connected.value = terminalKick.value == null
    }

    override fun stop() {
        operations += "stop"
        connected.value = false
    }

    override suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String) = Unit

    override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) = Unit

    override suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String) = Unit

    override suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

    override suspend fun sendSessionEnd(sessionId: String) = Unit

    override suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int) = Unit
}
