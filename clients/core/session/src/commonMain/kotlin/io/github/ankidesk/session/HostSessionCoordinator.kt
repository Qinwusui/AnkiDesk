@file:Suppress("TooManyFunctions") // Session lifecycle helpers share the host input ownership model.

package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.CpaceExchange
import io.github.ankidesk.crypto.CpaceRole
import io.github.ankidesk.crypto.InvalidPeerShareException
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.RelayStatus
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.proto.session.v1.AccessCredentialKind
import io.github.ankidesk.proto.session.v1.AuthRejectCode
import io.github.ankidesk.proto.session.v1.AuthResult
import io.github.ankidesk.proto.session.v1.ControlMessage
import io.github.ankidesk.proto.session.v1.CpaceClientFinish
import io.github.ankidesk.proto.session.v1.CpaceClientHello
import io.github.ankidesk.proto.session.v1.CpaceServerHello
import io.github.ankidesk.proto.session.v1.DisplayInfo
import io.github.ankidesk.proto.session.v1.InBandIce
import io.github.ankidesk.proto.session.v1.InBandSdp
import io.github.ankidesk.proto.session.v1.InBandSdpType
import io.github.ankidesk.proto.session.v1.InputEvent
import io.github.ankidesk.proto.session.v1.PointerInputStatus
import io.github.ankidesk.proto.session.v1.PointerMove
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.WebRtcEngine
import kotlin.math.min
import kotlin.time.ComparableTimeMark
import kotlin.time.Duration.Companion.seconds
import kotlin.time.TimeSource

private const val LOCKOUT_THRESHOLD = 5
private const val MAX_LOCKOUT_SHIFT = 5
private const val BASE_LOCKOUT_SECONDS = 15L
private const val MAX_LOCKOUT_SECONDS = 300L
private const val VIDEO_FPS = 30
private const val HOST_END_TIMEOUT_MS = 500L

@Suppress("TooManyFunctions") // Host lifecycle and session ownership are serialized by this coordinator.
internal class HostSessionCoordinator(
    private val signaling: SignalingService,
    private val webrtc: WebRtcEngine,
    private val hostAdapter: HostPlatformAdapter,
    private val localDeviceIdProvider: () -> String?,
    private val scope: CoroutineScope,
    private val clipboardEnabled: Boolean = false,
    private val clipboardAutoSync: () -> Boolean = { false },
    private val proxyActive: () -> Boolean = { false },
    private val controllerBusy: () -> Boolean = { false },
) {
    private val access = HostAccessPolicy()
    private val hostStatusFlow =
        MutableStateFlow(
            snapshotHostStatus(
                hostingEnabled = false,
                access = access,
                hostAdapter = hostAdapter,
                activeSessionId = null,
            ),
        )
    private var hostingEnabled: Boolean = false
    private var consecutiveFailures = 0
    private var lockedUntilMark: ComparableTimeMark? = null

    val exchange = MutableStateFlow<SessionExchange?>(null)

    private var activeSessionId: String? = null
    private var activeUsingRelay = false
    private var activeRelayStatus = RelayStatus.Direct
    private var activePc: AnkiPeerConnection? = null
    private var activeJob: Job? = null

    val hostStatus: StateFlow<HostAgentStatus> = hostStatusFlow.asStateFlow()
    private val lifecycle =
        HostLifecycleQueue(scope) { error ->
            hostStatusFlow.value = hostStatusFlow.value.copy(statusDetail = error.message ?: "Host operation failed")
        }

    init {
        scope.launch(start = CoroutineStart.UNDISPATCHED) {
            signaling.terminalKick.collect { reason ->
                if (reason != null) {
                    lifecycle.submit {
                        if (signaling.terminalKick.value == reason) stopAndClearNow()
                    }
                }
            }
        }
        scope.launch {
            signaling.events.collect { ev ->
                if (ev is SignalingEvent.IncomingConnect && ev.transferRoute == 0) lifecycle.submit { onIncomingConnect(ev) }
            }
        }
    }

    fun setAccessPassword(password: String) =
        lifecycle.submit {
            if (password.isNotEmpty() && signaling.terminalKick.value != null) return@submit
            access.setPermanent(password)
            consecutiveFailures = 0
            lockedUntilMark = null
            refreshReadinessNow()
        }

    fun setRequireAccessPassword(required: Boolean) =
        lifecycle.submit {
            if (signaling.terminalKick.value != null) return@submit
            access.setRequired(required)
            refreshReadinessNow()
        }

    fun refreshTemporaryPassword() =
        lifecycle.submit {
            access.invalidateResume()
            access.rotateTemporary()
            refreshReadinessNow()
        }

    suspend fun restoreAccessPolicy(permanent: String, required: Boolean) =
        lifecycle.call {
            if (signaling.terminalKick.value == null) {
                val changedPassword = access.permanent != permanent
                access.replace(permanent, required)
                if (changedPassword) {
                    consecutiveFailures = 0
                    lockedUntilMark = null
                }
                refreshReadinessNow()
            }
        }

    fun setHostingEnabled(enabled: Boolean) =
        lifecycle.submit {
            if (enabled && (signaling.terminalKick.value != null || controllerBusy())) return@submit
            hostingEnabled = enabled
            if (enabled) {
                hostAdapter.prepareHost()
            } else {
                val previous = activeSessionId
                access.invalidateResume()
                try {
                    cleanupNow(previous)
                } finally {
                    try {
                        hostAdapter.stopHost()
                    } finally {
                        if (previous != null) sendHostEnd(previous)
                        refreshReadinessNow()
                    }
                }
            }
            refreshReadinessNow()
        }

    // Serialize controller startup with host setup and native-input cleanup.
    suspend fun runAsController(action: suspend () -> Unit): Boolean =
        lifecycle.call {
            if (hostingEnabled || activeSessionId != null) {
                false
            } else {
                action()
                true
            }
        }

    fun refreshHostReadiness() =
        lifecycle.submit {
            val previous = activeSessionId
            // A prior denied native UP remains owned after peer cleanup. A normal recheck retries it on the host FIFO.
            if (previous == null && !hostAdapter.isInputReady()) hostAdapter.awaitInputRelease()
            if (previous != null && (!hostAdapter.isScreenCaptureReady() || !hostAdapter.isInputReady())) {
                try {
                    cleanupNow(previous)
                } finally {
                    sendHostEnd(previous)
                }
            }
            refreshReadinessNow()
        }

    suspend fun disconnectActiveSession() =
        lifecycle.call {
            val previous = activeSessionId
            if (previous != null) {
                try {
                    cleanupNow(previous)
                } finally {
                    sendHostEnd(previous)
                    refreshReadinessNow()
                }
            }
        }

    suspend fun stopAndClear() = lifecycle.call { stopAndClearNow() }

    private suspend fun stopAndClearNow() {
        val previous = activeSessionId
        hostingEnabled = false
        access.clear()
        consecutiveFailures = 0
        lockedUntilMark = null
        try {
            cleanupNow(previous)
        } finally {
            try {
                hostAdapter.stopHost()
            } finally {
                if (previous != null) sendHostEnd(previous)
                refreshReadinessNow()
            }
        }
    }

    private fun hostInputReady(): Boolean = hostAdapter.isScreenCaptureReady() && hostAdapter.isInputReady()

    private fun refreshReadinessNow() {
        hostStatusFlow.value = snapshotHostStatus(hostingEnabled, access, hostAdapter, activeSessionId).copy(
            usingRelay = activeUsingRelay, relayStatus = activeRelayStatus,
            statusDetail = when (activeRelayStatus) {
                RelayStatus.Active -> "Relay active"
                RelayStatus.Stopped -> "Relay authorization expired or stopped"
                RelayStatus.Denied -> "Relay access denied by server policy or budget"
                else -> ""
            },
        )
    }

    suspend fun disconnectActiveGuest() {
        val expectedSession = hostStatusFlow.value.activeSessionId ?: return
        lifecycle.call {
            if (activeSessionId == expectedSession) {
                access.invalidateResume(expectedSession)
                try {
                    cleanupNow(expectedSession)
                } finally {
                    sendHostEnd(expectedSession)
                }
            }
        }
    }

    private suspend fun sendHostEnd(sessionId: String) {
        withTimeoutOrNull(HOST_END_TIMEOUT_MS) { runCatchingNonCancel { signaling.sendSessionEnd(sessionId) } }
    }

    private fun cleanupOwned(sessionId: String) = lifecycle.submit { cleanupNow(sessionId) }

    private suspend fun onIncomingConnect(ev: SignalingEvent.IncomingConnect) {
        if (activeSessionId != null || controllerBusy()) {
            signaling.sendConnectResponse(ev.sessionId, accepted = false, SignalingRejectReason.Busy)
            return
        }
        val ready = hostingEnabled && hostInputReady()
        if (!ready || signaling.terminalKick.value != null) {
            signaling.sendConnectResponse(ev.sessionId, accepted = false, SignalingRejectReason.Declined)
            return
        }
        if (remainingLockoutSeconds(lockedUntilMark) > 0) {
            signaling.sendConnectResponse(ev.sessionId, accepted = false, SignalingRejectReason.LockedOut)
            return
        }
        activeSessionId = ev.sessionId
        refreshReadinessNow()
        activeJob = scope.launch(start = CoroutineStart.UNDISPATCHED) { runSession(ev.sessionId, ev.controllerDeviceId) }
        if (access.required) {
            signaling.sendConnectResponse(ev.sessionId, accepted = true)
        } else {
            signaling.acceptConnectionWithAccountAuth(ev.sessionId)
        }
    }

    @Suppress("TooGenericExceptionCaught")
    private suspend fun runSession(sessionId: String, controllerId: String) {
        val state = HostPeerSessionState(sessionId, controllerId)
        var lease: RelayLease? = null
        var peer: AnkiPeerConnection? = null
        try {
            coroutineScope {
                val ready = awaitSessionReady(signaling, sessionId)
                state.accountSecret = ready.accountCredential?.bytes
                val servers = ready.relayGrant?.let { grant ->
                    RelayLease(sessionId, grant, { peer?.close() }).also { lease = it }.start()
                } ?: ready.iceServers
                state.usingRelay = lease != null || proxyActive()
                state.relay = lease
                if (state.usingRelay && !hasTurn(servers)) throw RelayStoppedException("Relay unavailable; proxy requires a relay path")
                val pc = webrtc.createPeerConnection(servers, forceRelay = state.usingRelay).also { peer = it }
                lease?.let { grant ->
                    launch(start = CoroutineStart.UNDISPATCHED) {
                        grant.monitor(signaling, pc, controller = false) {
                            check(state.authenticated) { "Relay rotation requires an authenticated control channel" }
                            val offer = pc.createOffer()
                            pc.setLocalDescription(SignalingSdpType.Offer, offer)
                            val message = ControlMessage(
                                in_band_sdp = InBandSdp(type = InBandSdpType.IN_BAND_SDP_TYPE_OFFER, sdp = offer),
                            )
                            check(state.controlChannel?.send(ControlMessage.ADAPTER.encode(message)) == true)
                        }
                    }
                }
                val peerJob = launch(start = CoroutineStart.UNDISPATCHED) { collectPeerEvents(pc, state, this) }
                val signalJob =
                    launch(start = CoroutineStart.UNDISPATCHED) {
                        collectSignalingEvents(signaling, pc, sessionId, peerJob) { cleanupOwned(sessionId) }
                    }
                val assigned =
                    lifecycle.call {
                        if (activeSessionId == sessionId) {
                            activeUsingRelay = state.usingRelay
                            activeRelayStatus = if (state.usingRelay) RelayStatus.Active else RelayStatus.Direct
                            refreshReadinessNow()
                            activePc = pc
                            true
                        } else {
                            pc.close()
                            false
                        }
                    }
                if (assigned) {
                    signalJob.join()
                } else {
                    signalJob.cancel()
                    peerJob.cancel()
                }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            lifecycle.submit {
                if (activeSessionId == sessionId) {
                    if (e is RelayStoppedException) activeRelayStatus = RelayStatus.Stopped
                    if (e is SessionEndedException && e.reason == io.github.ankidesk.domain.session.SignalingEndReason.RelayDenied) activeRelayStatus = RelayStatus.Denied
                    cleanupNow(sessionId)
                    sendHostEnd(sessionId)
                }
            }
        } finally {
            peer?.close()
            lease?.release(signaling)
        }
    }

    private suspend fun collectPeerEvents(pc: AnkiPeerConnection, state: HostPeerSessionState, sessionScope: CoroutineScope) {
        pc.events.collect { pe ->
            when (pe) {
                is PeerEvent.IceCandidateDiscovered -> {
                    forwardHostIce(signaling, state, pe)
                }

                is PeerEvent.DataChannelOpened -> {
                    if (pe.channel.label == SESSION_EXCHANGE_CHANNEL && clipboardEnabled) {
                        if (state.authenticated && !state.exchangeAttached) {
                            state.exchangeAttached = true
                            sessionScope.launch { serveSessionExchange(pe.channel, exchange, initialAutoSync = clipboardAutoSync(),
                                pngAllowed = { state.directConfirmed && !state.usingRelay && !proxyActive() }) }
                        } else {
                            pe.channel.close()
                        }
                        return@collect
                    }
                    attachHostChannel(
                        ch = pe.channel,
                        state = state,
                        pc = pc,
                        scope = sessionScope,
                        onClientHello = { hello ->
                            lifecycle.submit {
                                if (activeSessionId == state.sessionId) handleClientHello(pc, state, pe.channel, hello)
                            }
                        },
                        onClientFinish = { finish -> handleClientFinish(pc, state, pe.channel, finish) },
                        onDisconnect = {
                            lifecycle.submit {
                                access.invalidateResume(state.sessionId)
                                cleanupNow(state.sessionId)
                            }
                        },
                        injectInput = { command -> injectSessionInput(state, command) },
                    )
                }

                is PeerEvent.ConnectionStatus -> {
                    state.relay?.noteConnection(pe.status, pe.usingRelay)
                    if (pe.status == PeerConnectionStatus.Connected) {
                        if (state.usingRelay && !pe.usingRelay) throw RelayStoppedException("Relay-only session selected a direct path")
                        state.directConfirmed = !pe.usingRelay
                    }
                    if (pe.usingRelay) {
                        state.usingRelay = true
                        lifecycle.submit {
                            if (activeSessionId == state.sessionId) {
                                activeUsingRelay = true
                                activeRelayStatus = RelayStatus.Active
                                refreshReadinessNow()
                            }
                        }
                    }
                    if (pe.status == PeerConnectionStatus.Failed || pe.status == PeerConnectionStatus.Closed) cleanupOwned(state.sessionId)
                }

                is PeerEvent.DataChannelStopped -> {
                    if (pe.label in REQUIRED_SESSION_CHANNELS) cleanupOwned(state.sessionId)
                }

                is PeerEvent.RemoteVideoTrack -> {}
            }
        }
    }

    private suspend fun injectSessionInput(state: HostPeerSessionState, command: RemoteInputCommand) =
        lifecycle.call {
            if (!state.authenticated || signaling.terminalKick.value != null) return@call
            if (hostingEnabled && activeSessionId == state.sessionId && hostInputReady()) {
                hostAdapter.injectInputReportingPointer(command)?.let { accepted -> state.updatePointerStatus(blocked = !accepted) }
            }
        }

    private fun handleClientHello(pc: AnkiPeerConnection, state: HostPeerSessionState, ch: AnkiDataChannel, hello: CpaceClientHello) {
        if (state.authenticated || state.helloHandled) return
        state.helloHandled = true
        state.proofRevision = access.revision
        val secret = selectHostSecret(access, state, hello)
        val lockRem = remainingLockoutSeconds(lockedUntilMark)
        val remoteFp = pc.remoteFingerprint
        val localFp = pc.localFingerprint
        val reply =
            when {
                lockRem > 0 -> {
                    ControlMessage(
                        auth_result =
                            AuthResult(
                                accepted = false,
                                reject_code = AuthRejectCode.AUTH_REJECT_CODE_LOCKED_OUT,
                                retry_after_seconds = lockRem,
                            ),
                    )
                }

                remoteFp == null || localFp == null -> {
                    ControlMessage(auth_result = AuthResult(accepted = false, reject_code = AuthRejectCode.AUTH_REJECT_CODE_MITM_MISMATCH))
                }

                secret == null -> {
                    passwordRequiredMessage()
                }

                else -> {
                    state.credentialKind = hello.credential_kind
                    deriveServerHelloOrReject(state, hello, secret, localDeviceIdProvider().orEmpty(), remoteFp, localFp)
                }
            }
        ch.send(ControlMessage.ADAPTER.encode(reply))
    }

    private suspend fun handleClientFinish(
        pc: AnkiPeerConnection,
        state: HostPeerSessionState,
        ch: AnkiDataChannel,
        finish: CpaceClientFinish,
    ) {
        val accepted = lifecycle.call { acceptProof(state, ch, finish) }
        if (!accepted) return
        val caps = hostAdapter.capabilities()
        ch.send(
            ControlMessage.ADAPTER.encode(
                ControlMessage(
                    auth_result =
                        AuthResult(
                            accepted = true,
                            capabilities = caps.toProto(),
                            temporary_session_resume_secret = state.resumeSecret,
                        ),
                ),
            ),
        )
        if (caps.displayWidth > 0 && caps.displayHeight > 0) {
            ch.send(ControlMessage.ADAPTER.encode(ControlMessage(display_info = DisplayInfo(caps.displayWidth, caps.displayHeight))))
        }
        state.relay?.let { lease ->
            lease.ensureValid()
            // Relay-only native peers cap all outbound video encodings at an aggregate 5 Mbps.
            // Reject a different server limit rather than silently exceed it.
            if (lease.maxTotalVideoBps != 5_000_000) throw RelayStoppedException("Unsupported relay video limit")
        }
        checkNotNull(pc.attachScreenVideoTrack(VIDEO_FPS)) { "Screen capture unavailable" }
        val mediaOffer = pc.createOffer()
        pc.setLocalDescription(SignalingSdpType.Offer, mediaOffer)
        ch.send(
            ControlMessage.ADAPTER.encode(
                ControlMessage(in_band_sdp = InBandSdp(type = InBandSdpType.IN_BAND_SDP_TYPE_OFFER, sdp = mediaOffer)),
            ),
        )
    }

    private suspend fun acceptProof(state: HostPeerSessionState, ch: AnkiDataChannel, finish: CpaceClientFinish): Boolean {
        val eligible = activeSessionId == state.sessionId && hostingEnabled && !state.authenticated
        if (!eligible || signaling.terminalKick.value != null) return false
        val key = state.sessionKey
        val ci = state.channelId
        val valid =
            key != null && ci != null &&
                CpaceSessionAuth.constantTimeEquals(
                    CpaceSessionAuth.deriveInitiatorMac(key, ci),
                    finish.initiator_mac.toByteArray(),
                )
        return when {
            !hostInputReady() -> {
                cleanupNow(state.sessionId)
                false
            }

            state.proofRevision != access.revision -> {
                ch.send(ControlMessage.ADAPTER.encode(passwordRequiredMessage()))
                false
            }

            !valid -> {
                if (state.credentialKind == AccessCredentialKind.ACCESS_CREDENTIAL_KIND_RESUME) {
                    ch.send(ControlMessage.ADAPTER.encode(passwordRequiredMessage()))
                } else {
                    rejectInvalidAuth(state.sessionId, ch)
                }
                false
            }

            else -> {
                consecutiveFailures = 0
                lockedUntilMark = null
                access.rotateTemporary()
                state.resumeSecret =
                    when (state.credentialKind) {
                        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_TEMPORARY,
                        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_RESUME,
                        -> {
                            access.issueResume(state.sessionId, state.controllerId).toByteString()
                        }

                        else -> {
                            access.invalidateResume()
                            okio.ByteString.EMPTY
                        }
                    }
                state.authenticated = true
                refreshReadinessNow()
                true
            }
        }
    }

    private suspend fun rejectInvalidAuth(sessionId: String, ch: AnkiDataChannel) {
        consecutiveFailures++
        val backoffSec = computeLockoutSeconds(consecutiveFailures)
        if (backoffSec > 0) lockedUntilMark = TimeSource.Monotonic.markNow() + backoffSec.seconds
        signaling.reportAuthFailure(sessionId, consecutiveFailures)
        val code = if (backoffSec > 0) AuthRejectCode.AUTH_REJECT_CODE_LOCKED_OUT else AuthRejectCode.AUTH_REJECT_CODE_WRONG_PASSWORD
        ch.send(
            ControlMessage.ADAPTER.encode(
                ControlMessage(auth_result = AuthResult(accepted = false, reject_code = code, retry_after_seconds = backoffSec)),
            ),
        )
    }

    private suspend fun cleanupNow(expectedSession: String?) {
        if (expectedSession == null || activeSessionId != expectedSession) return
        activeJob?.cancel()
        activeJob = null
        activeSessionId = null
        activeUsingRelay = false
        if (activeRelayStatus == RelayStatus.Active) activeRelayStatus = RelayStatus.Direct
        access.onSessionClosed(expectedSession)
        try {
            hostAdapter.awaitInputRelease()
        } finally {
            activePc?.close()
            activePc = null
            refreshReadinessNow()
        }
    }
}

private suspend fun collectSignalingEvents(
    signaling: SignalingService,
    pc: AnkiPeerConnection,
    sessionId: String,
    peerJob: Job,
    onCleanup: () -> Unit,
) {
    signaling.events.collect { ev ->
        when {
            ev is SignalingEvent.RemoteSdp && ev.sessionId == sessionId && ev.type == SignalingSdpType.Offer -> {
                pc.setRemoteDescription(ev.type, ev.sdp)
                val ans = pc.createAnswer()
                pc.setLocalDescription(SignalingSdpType.Answer, ans)
                signaling.sendSdp(sessionId, SignalingSdpType.Answer, ans)
            }

            ev is SignalingEvent.RemoteIce && ev.sessionId == sessionId -> {
                pc.addIceCandidate(ev.candidate, ev.sdpMid, ev.sdpMLineIndex)
            }

            ev is SignalingEvent.SessionEnded && ev.sessionId == sessionId -> {
                peerJob.cancel()
                onCleanup()
            }
        }
    }
}

private suspend fun forwardHostIce(signaling: SignalingService, state: HostPeerSessionState, pe: PeerEvent.IceCandidateDiscovered) {
    if (!state.authenticated) {
        signaling.sendIce(state.sessionId, pe.candidate, pe.sdpMid, pe.sdpMLineIndex)
    } else {
        state.controlChannel?.send(
            ControlMessage.ADAPTER.encode(ControlMessage(in_band_ice = InBandIce(pe.candidate, pe.sdpMid, pe.sdpMLineIndex))),
        )
    }
}

private suspend fun collectPointerChannel(
    ch: AnkiDataChannel,
    state: HostPeerSessionState,
    injectInput: suspend (RemoteInputCommand) -> Unit,
) {
    ch.incoming.collect { raw ->
        if (!state.authenticated) return@collect
        runCatchingNonCancel {
            val pm = PointerMove.ADAPTER.decode(raw)
            injectInput(RemoteInputCommand.MovePointer(pm.norm_x, pm.norm_y))
        }
    }
}

private suspend fun collectInputChannel(
    ch: AnkiDataChannel,
    state: HostPeerSessionState,
    injectInput: suspend (RemoteInputCommand) -> Unit,
) {
    ch.incoming.collect { raw ->
        if (!state.authenticated) return@collect
        runCatchingNonCancel {
            InputEvent.ADAPTER
                .decode(raw)
                .toDomainCommand()
                ?.let { injectInput(it) }
        }
    }
}

private fun attachHostChannel(
    ch: AnkiDataChannel,
    state: HostPeerSessionState,
    pc: AnkiPeerConnection,
    scope: CoroutineScope,
    onClientHello: (CpaceClientHello) -> Unit,
    onClientFinish: suspend (CpaceClientFinish) -> Unit,
    onDisconnect: () -> Unit,
    injectInput: suspend (RemoteInputCommand) -> Unit,
) {
    when (ch.label) {
        "control" -> {
            state.controlChannel = ch
            scope.launch(start = CoroutineStart.UNDISPATCHED) {
                readHostControlChannel(pc, ch, onClientHello, onClientFinish, onDisconnect)
            }
        }

        "pointer" -> {
            scope.launch(start = CoroutineStart.UNDISPATCHED) { collectPointerChannel(ch, state, injectInput) }
        }

        "input" -> {
            scope.launch(start = CoroutineStart.UNDISPATCHED) { collectInputChannel(ch, state, injectInput) }
        }
    }
}

private suspend fun readHostControlChannel(
    pc: AnkiPeerConnection,
    ch: AnkiDataChannel,
    onClientHello: (CpaceClientHello) -> Unit,
    onClientFinish: suspend (CpaceClientFinish) -> Unit,
    onDisconnect: () -> Unit,
) {
    ch.incoming.collect { bytes ->
        val msg = ControlMessage.ADAPTER.decode(bytes)
        when {
            msg.cpace_client_hello != null -> {
                onClientHello(msg.cpace_client_hello!!)
            }

            msg.cpace_client_finish != null -> {
                onClientFinish(msg.cpace_client_finish!!)
            }

            msg.in_band_sdp != null && msg.in_band_sdp!!.type == InBandSdpType.IN_BAND_SDP_TYPE_ANSWER -> {
                pc.setRemoteDescription(SignalingSdpType.Answer, msg.in_band_sdp!!.sdp)
            }

            msg.in_band_ice != null -> {
                pc.addIceCandidate(msg.in_band_ice!!.candidate, msg.in_band_ice!!.sdp_mid, msg.in_band_ice!!.sdp_m_line_index)
            }

            msg.disconnect != null -> {
                onDisconnect()
            }
        }
    }
}

private fun deriveServerHelloOrReject(
    state: HostPeerSessionState,
    hello: CpaceClientHello,
    secret: ByteArray,
    hostDeviceId: String,
    remoteFp: String,
    localFp: String,
): ControlMessage {
    val ci = CpaceSessionAuth.buildChannelIdentifier(state.sessionId, state.controllerId, hostDeviceId, remoteFp, localFp)
    val exchange = CpaceExchange.start(secret, ci, state.sessionId.encodeToByteArray())
    return try {
        val key = exchange.finish(CpaceRole.Responder, ByteArray(0), hello.share.toByteArray(), hello.associated_data.toByteArray())
        state.sessionKey = key
        state.channelId = ci
        ControlMessage(
            cpace_server_hello =
                CpaceServerHello(
                    share = exchange.share.toByteString(),
                    responder_mac = CpaceSessionAuth.deriveResponderMac(key, ci).toByteString(),
                ),
        )
    } catch (_: InvalidPeerShareException) {
        ControlMessage(auth_result = AuthResult(accepted = false, reject_code = AuthRejectCode.AUTH_REJECT_CODE_WRONG_PASSWORD))
    }
}

private fun computeLockoutSeconds(consecutiveFailures: Int): Int {
    if (consecutiveFailures < LOCKOUT_THRESHOLD) return 0
    val shift = (consecutiveFailures - LOCKOUT_THRESHOLD).coerceAtMost(MAX_LOCKOUT_SHIFT)
    return min(MAX_LOCKOUT_SECONDS, BASE_LOCKOUT_SECONDS shl shift).toInt()
}

private fun remainingLockoutSeconds(lockedUntilMark: ComparableTimeMark?): Int =
    lockedUntilMark?.let { (-it.elapsedNow().inWholeSeconds).coerceAtLeast(0L).toInt() } ?: 0

private fun snapshotHostStatus(
    hostingEnabled: Boolean,
    access: HostAccessPolicy,
    hostAdapter: HostPlatformAdapter,
    activeSessionId: String?,
): HostAgentStatus =
    HostAgentStatus(
        hostingEnabled = hostingEnabled,
        hasAccessPassword = access.permanent.isNotEmpty(),
        requireAccessPassword = access.required,
        temporaryPassword = access.temporary,
        accessPolicyConfigured = access.configured,
        screenCaptureReady = hostAdapter.isScreenCaptureReady(),
        inputReady = hostAdapter.isInputReady(),
        activeSessionId = activeSessionId,
        capabilities = hostAdapter.capabilities(),
    )

private fun selectHostSecret(access: HostAccessPolicy, state: HostPeerSessionState, hello: CpaceClientHello): ByteArray? =
    when (hello.credential_kind) {
        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_ACCOUNT -> state.accountSecret?.takeUnless { access.required }
        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_TEMPORARY -> access.temporary.value.encodeToByteArray()
        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_RESUME -> access.resumeFor(hello.resume_session_id, state.controllerId)
        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_UNSPECIFIED -> access.permanent.takeIf(String::isNotEmpty)?.encodeToByteArray()
    }

private fun passwordRequiredMessage() =
    ControlMessage(auth_result = AuthResult(accepted = false, reject_code = AuthRejectCode.AUTH_REJECT_CODE_PASSWORD_REQUIRED))

private class HostPeerSessionState(val sessionId: String, val controllerId: String) {
    @kotlin.concurrent.Volatile
    var usingRelay = false
    @kotlin.concurrent.Volatile
    var directConfirmed = false
    var relay: RelayLease? = null
    @kotlin.concurrent.Volatile
    var authenticated: Boolean = false
    var accountSecret: ByteArray? = null
    var proofRevision: Long = -1
    var helloHandled = false
    var credentialKind: AccessCredentialKind = AccessCredentialKind.ACCESS_CREDENTIAL_KIND_UNSPECIFIED
    var resumeSecret: okio.ByteString = okio.ByteString.EMPTY
    var controlChannel: AnkiDataChannel? = null
    var exchangeAttached = false
    private var pointerBlocked = false

    fun updatePointerStatus(blocked: Boolean) {
        if (pointerBlocked == blocked) return
        val notification = ControlMessage(pointer_input_status = PointerInputStatus(blocked))
        if (controlChannel?.send(ControlMessage.ADAPTER.encode(notification)) == true) pointerBlocked = blocked
    }

    var sessionKey: ByteArray? = null
    var channelId: ByteArray? = null
}
