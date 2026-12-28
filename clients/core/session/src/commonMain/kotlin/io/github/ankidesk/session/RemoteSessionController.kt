package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.selects.select
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.RelayStatus
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.proto.session.v1.AccessCredentialKind
import io.github.ankidesk.proto.session.v1.AuthRejectCode
import io.github.ankidesk.proto.session.v1.AuthResult
import io.github.ankidesk.proto.session.v1.ControlMessage
import io.github.ankidesk.proto.session.v1.Disconnect
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.RemoteVideoSink
import io.github.ankidesk.webrtc.WebRtcEngine

private const val ATTEMPT_TIMEOUT_MS = 25_000L
private const val RECOVERY_SECONDS = 30
private const val RETRY_DELAY_MS = 1_000L
private const val END_SESSION_TIMEOUT_MS = 500L

/** Each request and transport owns its resources; cancelled callbacks cannot modify a replacement. */
@Suppress("TooManyFunctions")
internal class RemoteSessionController(
    private val signaling: SignalingService,
    private val webrtc: WebRtcEngine,
    private val localDeviceIdProvider: () -> String?,
    private val scope: CoroutineScope,
    private val clipboardEnabled: Boolean = false,
    private val clipboardAutoSync: () -> Boolean = { false },
    private val proxyActive: () -> Boolean = { false },
) : RemoteControlController {
    private val lifecycle = Mutex()
    private val state = MutableStateFlow(RemoteSessionState())
    private val video = MutableStateFlow<RemoteVideoSink?>(null)
    val exchange = MutableStateFlow<SessionExchange?>(null)
    private var currentRequest: ControllerRequest? = null

    init {
        scope.launch(start = CoroutineStart.UNDISPATCHED) {
            signaling.terminalKick.collect { reason ->
                if (reason != null) {
                    lifecycle.withLock {
                        if (signaling.terminalKick.value != reason) return@withLock
                        currentRequest?.cancel()
                        currentRequest = null
                        video.value = null
                        if (state.value.phase != RemoteSessionPhase.Idle) {
                            state.value =
                                state.value.copy(
                                    phase = RemoteSessionPhase.Failed,
                                    errorMessage = kickMessage(reason),
                                    retryAvailable = false,
                                    reconnectSecondsRemaining = 0,
                                )
                        }
                    }
                }
            }
        }
    }

    override val sessionState = state.asStateFlow()
    val remoteVideoSink = video.asStateFlow()

    override suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) {
        start(ControllerRequest(targetDeviceId, targetDeviceName, accessPassword, forceRelay))
    }

    suspend fun start(request: ControllerRequest) = lifecycle.withLock { replaceRequest(request) }

    override suspend fun retry() {
        lifecycle.withLock {
            currentRequest?.takeIf { state.value.retryAvailable }?.retryTarget()?.let(::replaceRequest)
        }
    }

    private fun replaceRequest(request: ControllerRequest) {
        currentRequest?.cancel()
        video.value = null
        signaling.terminalKick.value?.let { reason ->
            request.cancel()
            currentRequest = null
            state.value =
                RemoteSessionState(
                    peerDeviceId = request.deviceId,
                    peerDeviceName = request.deviceName,
                    phase = RemoteSessionPhase.Failed,
                    errorMessage = kickMessage(reason),
                )
            return
        }
        currentRequest = request
        request.preferRelay = request.forceRelay || proxyActive()
        state.value =
            RemoteSessionState(
                peerDeviceId = request.deviceId.ifBlank { null },
                peerDeviceName = request.deviceName,
                phase = RemoteSessionPhase.Signaling,
                forceRelay = request.forceRelay,
                relayStatus = if (request.preferRelay) RelayStatus.Requested else RelayStatus.Direct,
                displayCount = request.displays,
                switchingDisplay = request.displays > 1,
                targetConnectCode = request.connectCode,
                qualityPreset = request.qualityPreset,
            )
        request.job = scope.launch(start = CoroutineStart.LAZY) { runRequest(request) }
        request.job?.start()
    }

    suspend fun selectDisplay(sessionId: String, index: Int) = lifecycle.withLock {
        val request = currentRequest ?: return@withLock
        val attempt = request.attempt ?: return@withLock
        if (attempt.sessionId != sessionId || state.value.phase != RemoteSessionPhase.Active || signaling.terminalKick.value != null) return@withLock
        val displays = attempt.displays ?: return@withLock
        val change = displays.request(index) ?: return@withLock
        video.value = null
        state.value = state.value.copy(switchingDisplay = true, videoWidth = 0, videoHeight = 0)
        val encoded = ControlMessage.ADAPTER.encode(ControlMessage(display_subscription = change))
        if (runCatching { attempt.control?.send(encoded) }.getOrNull() != true) {
            attempt.failedInputWrite.complete(Unit)
        }
    }

    private suspend fun displayReady(request: ControllerRequest, attempt: ControllerAttempt, next: DisplaySelection.Route) {
        val displays = checkNotNull(attempt.displays)
        val sink = displays.awaitFrame(next)
        lifecycle.withLock {
            if (currentRequest !== request || request.attempt !== attempt || state.value.phase != RemoteSessionPhase.Active) return@withLock
            video.value = sink
            displays.enable(next)
            state.value = state.value.copy(selectedDisplay = next.index, switchingDisplay = false)
        }
    }

    override fun sendInput(command: RemoteInputCommand) {
        val current = state.value
        if (current.phase != RemoteSessionPhase.Active || current.switchingDisplay || signaling.terminalKick.value != null) return
        val attempt = currentRequest?.attempt?.takeIf { it.sessionId == current.sessionId } ?: return
        val (channel, bytes) = command.encodeToChannelBytes(++attempt.pointerSequence)
        val displays = attempt.displays
        val packet = if (displays != null) displays.wrap(bytes) ?: return else attempt.wrapSingleDisplayInput(bytes)
        val pointer = channel == "pointer"
        val transport = if (pointer) attempt.pointer else attempt.input
        val open = runCatching { transport?.isOpen == true }.getOrDefault(false)
        if (!open) {
            attempt.failedInputWrite.complete(Unit)
        } else if (transport?.send(packet) != true && !pointer) {
            // Losing a reliable button/key transition can leave input stuck on the host.
            attempt.failedInputWrite.complete(Unit)
        }
    }

    override suspend fun disconnect(reason: String) {
        val cleanup =
            lifecycle.withLock {
                val request = currentRequest
                val attempt = request?.attempt
                attempt?.control?.let { channel ->
                    runCatching { channel.send(ControlMessage.ADAPTER.encode(ControlMessage(disconnect = Disconnect(reason = reason)))) }
                }
                request?.cancel()
                currentRequest = null
                video.value = null
                state.value = RemoteSessionState()
                attempt ?: request?.lastAttempt
            }
        cleanup?.endSignaling(::endSession)
    }

    private suspend fun runRequest(request: ControllerRequest) =
        coroutineScope {
            val terminalEvents =
                launch(start = CoroutineStart.UNDISPATCHED) {
                    signaling.events.collect { event ->
                        if (event is SignalingEvent.SessionEnded && !event.reason.isTransient()) {
                            lifecycle.withLock {
                                if (currentRequest === request && state.value.sessionId == event.sessionId) {
                                    request.terminal.complete(
                                        AttemptFailure(
                                            endReasonMessage(event.reason),
                                            terminal = true,
                                            hostBusy = event.reason == SignalingEndReason.HostBusy,
                                            codeDisabled = event.reason == SignalingEndReason.CodeDisabled,
                                        ),
                                    )
                                }
                            }
                        }
                    }
                }
            try {
                runAttempts(request, this)
            } finally {
                terminalEvents.cancel()
                if (!currentCoroutineContext().isActive) {
                    withContext(NonCancellable) { lifecycle.withLock { request.cancel() } }
                }
            }
        }

    private suspend fun runAttempts(request: ControllerRequest, owner: CoroutineScope) {
        var keepRunning = true
        while (keepRunning && isCurrent(request)) {
            keepRunning = runNextAttempt(request, owner)
        }
    }

    private suspend fun runNextAttempt(request: ControllerRequest, owner: CoroutineScope): Boolean {
        val window = request.recovery
        if (window != null) {
            val failure = awaitRecoveryPause(request, window, owner)
            if (failure != null) {
                fail(request, failure)
                return false
            }
        }
        val attempt = ControllerAttempt(randomUuidV4(), request.displays)
        return if (beginAttempt(request, attempt)) {
            try {
                val outcome = awaitAttemptResult(request, attempt, window, owner)
                val relayRetry = outcome.transportFailure && attempt.canRequestRelay && !attempt.usingRelay &&
                    !request.preferRelay && !request.relayRetried && !outcome.terminal && !outcome.timedOut
                releaseAttempt(request, attempt)
                attempt.relay?.release(signaling)
                if (relayRetry && isCurrent(request)) {
                    attempt.endSignaling(::endSession)
                    request.relayRetried = true
                    request.preferRelay = true
                    update(request) { it.copy(phase = RemoteSessionPhase.Reconnecting, relayStatus = RelayStatus.Requested) }
                    // Allow host-side input and ownership cleanup before the fresh accepted desktop.
                    delay(RETRY_DELAY_MS)
                    true
                } else {
                    handleOutcome(request, outcome, owner)
                }
            } finally {
                withContext(NonCancellable) { releaseAttempt(request, attempt) }
                attempt.relay?.release(signaling)
                attempt.endSignaling(::endSession)
            }
        } else {
            false
        }
    }

    private suspend fun handleOutcome(request: ControllerRequest, outcome: AttemptFailure, owner: CoroutineScope): Boolean =
        when {
            !isCurrent(request) -> {
                false
            }

            outcome.terminal || outcome.timedOut || !request.established -> {
                fail(request, outcome)
                false
            }

            else -> {
                if (request.recovery == null) startRecovery(request, owner)
                true
            }
        }

    private suspend fun awaitRecoveryPause(request: ControllerRequest, window: RecoveryWindow, owner: CoroutineScope): AttemptFailure? {
        val pause = owner.async { delay(RETRY_DELAY_MS) }
        return try {
            select {
                request.terminal.onAwait { it }
                window.expired.onAwait { AttemptFailure("Connection recovery timed out", timedOut = true) }
                pause.onAwait { null }
            }
        } finally {
            pause.cancel()
        }
    }

    private suspend fun awaitAttemptResult(
        request: ControllerRequest,
        attempt: ControllerAttempt,
        window: RecoveryWindow?,
        owner: CoroutineScope,
    ): AttemptFailure {
        val task = owner.async { attemptResult(request, attempt) }
        return try {
            select {
                request.terminal.onAwait { it }
                task.onAwait { it }
                window?.expired?.onAwait { AttemptFailure("Connection recovery timed out", timedOut = true) }
            }
        } finally {
            task.cancelAndJoin()
        }
    }

    @Suppress("TooGenericExceptionCaught")
    private suspend fun attemptResult(request: ControllerRequest, attempt: ControllerAttempt): AttemptFailure =
        try {
            runAttempt(request, attempt)
        } catch (e: TimeoutCancellationException) {
            AttemptFailure(e.message ?: "Connection timed out", transportFailure = attempt.transportConnecting)
        } catch (e: CancellationException) {
            throw e
        } catch (e: RelayStoppedException) {
            AttemptFailure(e.message.orEmpty(), terminal = true, relayStopped = true)
        } catch (e: TerminalSessionException) {
            AttemptFailure(
                e.message.orEmpty(),
                terminal = true,
                retryAfterSeconds = e.retryAfterSeconds,
                passwordRejected = e.passwordRejected,
                passwordRequired = e.passwordRequired,
            )
        } catch (e: SessionEndedException) {
            AttemptFailure(
                endReasonMessage(e.reason),
                terminal = !e.reason.isTransient(),
                hostBusy = e.reason == SignalingEndReason.HostBusy,
                codeDisabled = e.reason == SignalingEndReason.CodeDisabled,
            )
        } catch (e: Exception) {
            AttemptFailure(e.message ?: "Connection interrupted", transportFailure = e is DirectTransportException)
        }

    private suspend fun runAttempt(request: ControllerRequest, attempt: ControllerAttempt): Nothing =
        coroutineScope {
            val ready = requestAndAwaitReady(request.deviceId, request.connectCode, attempt.sessionId, request.preferRelay)
            attempt.canRequestRelay = ready.canRequestRelay
            val grant = ready.relayGrant
            val servers = if (grant != null) {
                RelayLease(attempt.sessionId, grant, attempt::close).also { attempt.relay = it }.start()
            } else if (ready.canRequestRelay) {
                if (request.preferRelay) throw RelayStoppedException("Relay authorization was not granted")
                stunOnly(ready.iceServers)
            } else {
                ready.iceServers // Legacy/custom and lab endpoints retain their ICE contract.
            }
            attempt.usingRelay = grant != null || request.preferRelay || proxyActive()
            if (attempt.usingRelay && !hasTurn(servers)) throw RelayStoppedException("Relay unavailable; proxy or relay-only connection cannot use a direct path")
            update(request) { it.copy(usingRelay = attempt.usingRelay, relayStatus = if (attempt.usingRelay) RelayStatus.Active else RelayStatus.Direct) }
            val resolvedPeerId = ready.peerDeviceId.ifBlank { request.deviceId }
            val resolvedPeerName = ready.peerDeviceName.ifBlank { request.deviceName }
            val resolvedPlatform = DevicePlatform.fromWireName(ready.peerPlatform)
            if (resolvedPeerId != request.deviceId || resolvedPlatform != null) {
                update(request) {
                    it.copy(
                        peerDeviceId = resolvedPeerId.ifBlank { it.peerDeviceId },
                        peerDeviceName = resolvedPeerName.ifBlank { it.peerDeviceName },
                        peerPlatform = resolvedPlatform ?: it.peerPlatform,
                    )
                }
            }
            val credential = request.pakeCredential(ready)
            phase(request, RemoteSessionPhase.Connecting)
            val peer = preparePeer(request, attempt, servers)
            attempt.transportConnecting = true
            attempt.relay?.let { lease -> launch(start = CoroutineStart.UNDISPATCHED) { lease.monitor(signaling, peer, controller = true) } }
            val channelsOpened = CompletableDeferred<Unit>()
            launch(start = CoroutineStart.UNDISPATCHED) { collectSignaling(attempt) }
            launch(start = CoroutineStart.UNDISPATCHED) { collectPeer(request, attempt, channelsOpened) }
            launch(start = CoroutineStart.UNDISPATCHED) {
                signaling.connected.first { !it }
                error("Signaling connection interrupted")
            }
            launch(start = CoroutineStart.UNDISPATCHED) {
                attempt.failedInputWrite.await()
                error("Remote input channel stopped responding")
            }
            val offer = peer.createOffer()
            peer.setLocalDescription(SignalingSdpType.Offer, offer)
            signaling.sendSdp(attempt.sessionId, SignalingSdpType.Offer, offer)
            val channelsReady =
                withTimeoutOrNull(ATTEMPT_TIMEOUT_MS) {
                    channelsOpened.await()
                    true
                } ?: false
            if (!channelsReady) throw DirectTransportException("Remote input channels did not open")
            attempt.transportConnecting = false
            phase(request, RemoteSessionPhase.Authenticating)
            val useAutoDisplays = request.autoDisplays && request.displays == 1 && resolvedPlatform != DevicePlatform.Android
            val clientOptions =
                if (request.displays > 1 || useAutoDisplays || request.qualityPreset != VideoQualityPreset.Smart) {
                    videoProfilePreferences(request.qualityPreset, request.displays, useAutoDisplays)
                } else {
                    byteArrayOf()
                }
            val auth =
                performControllerCpace(
                    sessionId = attempt.sessionId,
                    controllerId = localDeviceIdProvider().orEmpty(),
                    hostId = resolvedPeerId,
                    credential = credential,
                    pc = peer,
                    controlCh = attempt.control!!,
                    scope = this,
                    onDisplayInfo = { w, h -> update(request) { it.copy(videoWidth = w, videoHeight = h) } },
                    onCodecNegotiated = { codec -> update(request) { it.copy(negotiatedCodec = codec.ifBlank { it.negotiatedCodec }) } },
                    onPointerStatus = { blocked -> update(request) { it.copy(pointerInputBlocked = blocked) } },
                    onFail = { throw TerminalSessionException(it) },
                    displays = attempt.displays,
                    onDisplayAck = { next -> launch { displayReady(request, attempt, next) } },
                    clientOptions = clientOptions,
                    autoDisplays = useAutoDisplays,
                    onAutoDisplays = { discovered ->
                        lifecycle.withLock {
                            if (currentRequest === request && request.attempt === attempt) {
                                attempt.displays = discovered
                                state.value = state.value.copy(displayCount = discovered.count, switchingDisplay = true)
                            }
                        }
                    },
                    onSingleDisplayPulse = { pulse ->
                        if (pulse.input_epoch.size == 16) {
                            attempt.singleDisplayInputEpoch.value = pulse.input_epoch
                        }
                    },
                ) ?: throw TerminalSessionException("Authentication failed")
            if (!auth.accepted) throw auth.rejection(credential.kind)
            lifecycle.withLock {
                if (currentRequest === request && state.value.phase != RemoteSessionPhase.Failed) {
                    request.updateCredentialAfterAcceptance(credential.kind, attempt.sessionId, auth)
                    request.established = true
                    request.recovery?.cancel()
                    request.recovery = null
                    state.value =
                        state.value.copy(
                            phase = RemoteSessionPhase.Active,
                            capabilities = auth.capabilities?.toDomain() ?: state.value.capabilities,
                            reconnectSecondsRemaining = 0,
                            reconnectAttempt = 0,
                            errorMessage = null,
                        )
                }
            }
            attempt.displays?.let { displays ->
                launch { displays.heartbeat(checkNotNull(attempt.control)) }
                launch { displayReady(request, attempt, displays.current) }
            }
            if (clipboardEnabled) {
                launch {
                    val extra = runCatching { peer.createDataChannel(SESSION_EXCHANGE_CHANNEL, ordered = true) }.getOrNull()
                    if (extra != null) serveSessionExchange(extra, exchange, waitOpen = true, initialAutoSync = clipboardAutoSync(),
                        pngAllowed = { attempt.directConfirmed && !attempt.usingRelay && !proxyActive() })
                }
            }
            sampleConnectionLatency(request, attempt, peer)
            awaitCancellation()
        }

    private suspend fun sampleConnectionLatency(request: ControllerRequest, attempt: ControllerAttempt, peer: AnkiPeerConnection) {
        while (currentCoroutineContext().isActive) {
            val millis = withTimeoutOrNull(LATENCY_SAMPLE_TIMEOUT_MS) { readRoundTripTime(peer) }
            update(request) { state ->
                if (request.attempt === attempt && state.phase == RemoteSessionPhase.Active) {
                    state.copy(roundTripTimeMillis = millis)
                } else {
                    state
                }
            }
            delay(LATENCY_SAMPLE_INTERVAL_MS)
        }
    }

    @Suppress("TooGenericExceptionCaught") // Missing diagnostics must not interrupt the remote session.
    private suspend fun readRoundTripTime(peer: AnkiPeerConnection): Int? =
        try {
            peer.roundTripTimeMillis()
        } catch (e: CancellationException) {
            throw e
        } catch (_: Exception) {
            null
        }

    private suspend fun requestAndAwaitReady(deviceId: String, connectCode: String, sessionId: String, preferRelay: Boolean): SignalingEvent.SessionReady =
        withTimeout(ATTEMPT_TIMEOUT_MS) {
            signaling.connected.first { it }
            // Subscribe before the request so a fast reply doesn't depend on the replay buffer.
            val pending = async(start = CoroutineStart.UNDISPATCHED) { awaitSessionReady(signaling, sessionId) }
            if (connectCode.isNotBlank()) {
                signaling.requestConnectionByCode(sessionId, connectCode, preferRelay)
            } else {
                signaling.requestConnectionWithAccountAuth(sessionId, deviceId, preferRelay)
            }
            pending.await()
        }

    private suspend fun preparePeer(
        request: ControllerRequest,
        attempt: ControllerAttempt,
        iceServers: List<IceServerConfig>,
    ): AnkiPeerConnection =
        lifecycle.withLock {
            if (currentRequest !== request || request.attempt !== attempt) throw CancellationException("Superseded session")
            webrtc.createPeerConnection(iceServers, attempt.usingRelay).also { peer ->
                attempt.peer = peer
                attempt.control = peer.createDataChannel("control", ordered = true)
                attempt.input = peer.createDataChannel("input", ordered = true)
                attempt.pointer = peer.createDataChannel("pointer", ordered = false, maxRetransmits = 0)
            }
        }

    private suspend fun collectSignaling(attempt: ControllerAttempt) {
        val peer = attempt.peer!!
        signaling.events.collect { event ->
            when {
                event is SignalingEvent.RemoteSdp && event.sessionId == attempt.sessionId && event.type == SignalingSdpType.Answer -> {
                    peer.setRemoteDescription(event.type, event.sdp)
                }

                event is SignalingEvent.RemoteIce && event.sessionId == attempt.sessionId -> {
                    runCatchingNonCancel { peer.addIceCandidate(event.candidate, event.sdpMid, event.sdpMLineIndex) }
                }

                event is SignalingEvent.SessionEnded && event.sessionId == attempt.sessionId -> {
                    throw SessionEndedException(event.reason)
                }
            }
        }
    }

    private suspend fun collectPeer(request: ControllerRequest, attempt: ControllerAttempt, opened: CompletableDeferred<Unit>) {
        val channelLabels = mutableSetOf<String>()
        attempt.peer!!.events.collect { event ->
            when (event) {
                is PeerEvent.IceCandidateDiscovered -> {
                    signaling.sendIce(attempt.sessionId, event.candidate, event.sdpMid, event.sdpMLineIndex)
                }

                is PeerEvent.DataChannelOpened -> {
                    channelLabels += event.channel.label
                    if (channelLabels.containsAll(REQUIRED_SESSION_CHANNELS)) opened.complete(Unit)
                }

                is PeerEvent.DataChannelStopped -> {
                    check(event.label !in REQUIRED_SESSION_CHANNELS) { "Remote input channel closed: ${event.label}" }
                }

                is PeerEvent.RemoteVideoTrack -> {
                    lifecycle.withLock {
                        if (currentRequest === request && request.attempt === attempt) {
                            val displays = attempt.displays
                            if (displays != null) {
                                displays.attach(event.mid, event.sink)
                            } else {
                                attempt.sink?.takeIf { it !== event.sink }?.release()
                                attempt.sink = event.sink
                                video.value = event.sink
                            }
                        } else {
                            event.sink.release()
                        }
                    }
                }

                is PeerEvent.ConnectionStatus -> {
                    attempt.relay?.noteConnection(event.status, event.usingRelay)
                    if (event.status in LOST_PEER_STATES) throw DirectTransportException("Remote connection interrupted")
                    if (event.status == PeerConnectionStatus.Connected) {
                        if (attempt.usingRelay && !event.usingRelay) throw RelayStoppedException("Relay-only session selected a direct path")
                        attempt.directConfirmed = !event.usingRelay
                    }
                    if (event.usingRelay) attempt.usingRelay = true
                    update(request) {
                        it.copy(
                            usingRelay = attempt.usingRelay,
                            relayStatus = if (attempt.usingRelay) RelayStatus.Active else it.relayStatus,
                            negotiatedCodec = event.negotiatedCodec.ifBlank { it.negotiatedCodec },
                        )
                    }
                }
            }
        }
    }

    private suspend fun startRecovery(request: ControllerRequest, owner: CoroutineScope) {
        lifecycle.withLock {
            if (currentRequest !== request) return
            val window = RecoveryWindow()
            request.recovery = window
            state.value = state.value.copy(phase = RemoteSessionPhase.Reconnecting, reconnectSecondsRemaining = RECOVERY_SECONDS)
            window.job =
                owner.launch(start = CoroutineStart.UNDISPATCHED) {
                    // The deadline is independent of progress rendering and attempt/handshake timeouts.
                    launch(start = CoroutineStart.UNDISPATCHED) {
                        delay(RECOVERY_SECONDS * RETRY_DELAY_MS)
                        lifecycle.withLock {
                            if (currentRequest === request && request.recovery === window) {
                                window.expired.complete(Unit)
                                request.recovery = null
                                state.value =
                                    state.value.copy(
                                        phase = RemoteSessionPhase.Failed,
                                        errorMessage = "Connection recovery timed out",
                                        retryAvailable = request.password.isNotEmpty(),
                                        reconnectSecondsRemaining = 0,
                                    )
                                window.cancel()
                            }
                        }
                    }
                    repeat(RECOVERY_SECONDS) { elapsed ->
                        delay(RETRY_DELAY_MS)
                        lifecycle.withLock {
                            if (currentRequest === request && request.recovery === window) {
                                state.value = state.value.copy(reconnectSecondsRemaining = RECOVERY_SECONDS - elapsed - 1)
                            }
                        }
                    }
                }
        }
    }

    private suspend fun beginAttempt(request: ControllerRequest, attempt: ControllerAttempt): Boolean =
        lifecycle.withLock {
            if (currentRequest !== request) return@withLock false
            signaling.terminalKick.value?.let { reason ->
                request.password = ""
                state.value =
                    state.value.copy(phase = RemoteSessionPhase.Failed, retryAvailable = false, errorMessage = kickMessage(reason))
                return@withLock false
            }
            request.attempt = attempt
            request.lastAttempt = attempt
            state.value =
                state.value.copy(
                    sessionId = attempt.sessionId,
                    displayCount = request.displays,
                    selectedDisplay = 0,
                    switchingDisplay = request.displays > 1,
                    phase = if (request.recovery == null) RemoteSessionPhase.Signaling else RemoteSessionPhase.Reconnecting,
                    reconnectAttempt = if (request.recovery == null) 0 else state.value.reconnectAttempt + 1,
                    usingRelay = false,
                    relayStatus = if (request.preferRelay) RelayStatus.Requested else RelayStatus.Direct,
                    negotiatedCodec = "",
                    roundTripTimeMillis = null,
                    pointerInputBlocked = false,
                    errorMessage = null,
                    retryAvailable = false,
                )
            true
        }

    private suspend fun releaseAttempt(request: ControllerRequest, attempt: ControllerAttempt) {
        lifecycle.withLock {
            if (currentRequest === request && request.attempt === attempt) {
                request.attempt = null
                if (state.value.roundTripTimeMillis != null) state.value = state.value.copy(roundTripTimeMillis = null)
                video.value = null
            }
            attempt.close()
        }
    }

    private suspend fun fail(request: ControllerRequest, outcome: AttemptFailure) {
        lifecycle.withLock {
            if (currentRequest !== request) return
            request.recovery?.cancel()
            request.recovery = null
            val cleared = outcome.passwordRejected && request.usedSavedPassword
            if (outcome.passwordRejected && request.passwordKind == ConnectionPasswordKind.Permanent) {
                notifyPasswordResult(request, ConnectionPasswordResult.Rejected)
            }
            if (outcome.terminal) {
                request.password = ""
                request.temporaryResume?.secret?.fill(0)
                request.temporaryResume = null
            }
            state.value =
                state.value.copy(
                    phase = RemoteSessionPhase.Failed,
                    errorMessage = outcome.message,
                    retryAfterSeconds = outcome.retryAfterSeconds,
                    retryAvailable = !outcome.terminal,
                    passwordRejected = outcome.passwordRejected,
                    passwordRequired = outcome.passwordRequired || cleared,
                    savedPasswordCleared = cleared,
                    hostBusy = outcome.hostBusy,
                    codeDisabled = outcome.codeDisabled,
                    relayStatus = when {
                        outcome.relayStopped -> RelayStatus.Stopped
                        outcome.message == endReasonMessage(SignalingEndReason.RelayDenied) -> RelayStatus.Denied
                        else -> state.value.relayStatus
                    },
                    reconnectSecondsRemaining = 0,
                )
        }
    }

    private suspend fun phase(request: ControllerRequest, phase: RemoteSessionPhase) =
        update(request) { if (request.recovery == null) it.copy(phase = phase) else it }

    private suspend fun update(request: ControllerRequest, transform: (RemoteSessionState) -> RemoteSessionState) {
        lifecycle.withLock {
            if (currentRequest === request && state.value.phase != RemoteSessionPhase.Failed) state.value = transform(state.value)
        }
    }

    private suspend fun isCurrent(request: ControllerRequest): Boolean =
        lifecycle.withLock { currentRequest === request && state.value.phase != RemoteSessionPhase.Failed }

    private suspend fun endSession(sessionId: String) {
        withTimeoutOrNull(END_SESSION_TIMEOUT_MS) { runCatchingNonCancel { signaling.sendSessionEnd(sessionId) } }
    }
}

private const val LATENCY_SAMPLE_INTERVAL_MS = 2_000L
private const val LATENCY_SAMPLE_TIMEOUT_MS = 1_500L

private val LOST_PEER_STATES = setOf(PeerConnectionStatus.Disconnected, PeerConnectionStatus.Failed, PeerConnectionStatus.Closed)

private class DirectTransportException(message: String) : Exception(message)

internal class SessionEndedException(val reason: SignalingEndReason) : Exception(endReasonMessage(reason))

private class TerminalSessionException(
    message: String,
    val retryAfterSeconds: Int = 0,
    val passwordRejected: Boolean = false,
    val passwordRequired: Boolean = false,
) : Exception(message)

private fun ControllerRequest.pakeCredential(ready: SignalingEvent.SessionReady): PakeCredential {
    val account = ready.accountCredential
    val resume = temporaryResume
    return when {
        account != null -> {
            PakeCredential(account.bytes.copyOf(), AccessCredentialKind.ACCESS_CREDENTIAL_KIND_ACCOUNT)
        }

        resume != null -> {
            PakeCredential(resume.secret.copyOf(), AccessCredentialKind.ACCESS_CREDENTIAL_KIND_RESUME, resume.sessionId)
        }

        password.isBlank() -> {
            throw TerminalSessionException("Access password required", passwordRequired = true)
        }

        passwordKind == ConnectionPasswordKind.Temporary -> {
            PakeCredential(
                password.encodeToByteArray(),
                AccessCredentialKind.ACCESS_CREDENTIAL_KIND_TEMPORARY,
            )
        }

        else -> {
            PakeCredential(password.encodeToByteArray(), AccessCredentialKind.ACCESS_CREDENTIAL_KIND_UNSPECIFIED)
        }
    }
}

private fun ControllerRequest.updateCredentialAfterAcceptance(kind: AccessCredentialKind, sessionId: String, auth: AuthResult) {
    when (kind) {
        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_UNSPECIFIED -> {
            notifyPasswordResult(this, ConnectionPasswordResult.Accepted)
        }

        AccessCredentialKind.ACCESS_CREDENTIAL_KIND_ACCOUNT -> {
            Unit
        }

        else -> {
            password = ""
            temporaryResume?.secret?.fill(0)
            temporaryResume =
                auth.temporary_session_resume_secret
                    .takeIf { it.size == SESSION_SECRET_BYTES }
                    ?.let { TemporaryResumeProof(sessionId, it.toByteArray()) }
        }
    }
}

private fun notifyPasswordResult(request: ControllerRequest, result: ConnectionPasswordResult) {
    runCatching { request.onPasswordResult?.invoke(result, request.password) }
}

internal data class AttemptFailure(
    val message: String,
    val terminal: Boolean = false,
    val timedOut: Boolean = false,
    val retryAfterSeconds: Int = 0,
    val passwordRejected: Boolean = false,
    val passwordRequired: Boolean = false,
    val hostBusy: Boolean = false,
    val codeDisabled: Boolean = false,
    val transportFailure: Boolean = false,
    val relayStopped: Boolean = false,
)

private fun SignalingEndReason.isTransient(): Boolean = this == SignalingEndReason.TargetOffline || this == SignalingEndReason.Timeout

private fun AuthResult.rejection(kind: AccessCredentialKind) =
    TerminalSessionException(
        authErrorText(reject_code, retry_after_seconds),
        retry_after_seconds,
        passwordRejected =
            reject_code == AuthRejectCode.AUTH_REJECT_CODE_WRONG_PASSWORD &&
                (
                    kind == AccessCredentialKind.ACCESS_CREDENTIAL_KIND_UNSPECIFIED ||
                        kind == AccessCredentialKind.ACCESS_CREDENTIAL_KIND_TEMPORARY
                ),
        passwordRequired = reject_code == AuthRejectCode.AUTH_REJECT_CODE_PASSWORD_REQUIRED,
    )

internal fun kickMessage(reason: SignalingKickReason): String =
    when (reason) {
        SignalingKickReason.DeviceRevoked -> "This device was revoked; sign in again to register it"
        SignalingKickReason.Replaced -> "This device connected elsewhere; sign in again to reconnect"
        SignalingKickReason.TokenExpired -> "Account token expired"
        SignalingKickReason.Unspecified -> "Signaling access was ended by the server; sign in again"
    }
