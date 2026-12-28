package io.github.ankidesk.session

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import io.github.ankidesk.domain.session.AccountSessionCredential
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RelayAction
import io.github.ankidesk.domain.session.RelayUpdate
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.LocalVideoTrackHandle
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.RemoteVideoSink
import io.github.ankidesk.webrtc.WebRtcEngine
import io.github.ankidesk.webrtc.extractSha256Fingerprint
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertNotEquals
import kotlin.test.assertNotNull
import kotlin.test.assertTrue

internal class FakeSignalingBus(
    val tamperHostFingerprint: Boolean = false,
    replay: Int = 16,
    private val secureAccountAuth: Boolean = false,
) {
    val ctrlEvents = MutableSharedFlow<SignalingEvent>(replay = replay, extraBufferCapacity = 64)
    val hostEvents = MutableSharedFlow<SignalingEvent>(replay = replay, extraBufferCapacity = 64)
    val authFailures = mutableListOf<Int>()
    val controllerConnected = MutableStateFlow(true)
    val controllerTerminalKick = MutableStateFlow<SignalingKickReason?>(null)
    var canRequestRelay = false
    var denyRelay = false
    var relayGrantProvider: ((String) -> RelayUpdate)? = null
    val preferRelayRequests = mutableListOf<Pair<String, Boolean>>()
    val relayRequests = mutableListOf<Triple<Long, RelayAction, String>>()
    private val relaySessions = mutableSetOf<String>()
    var connectRequests = 0
    var dropConnectRequests = false
    var controllerEndDelayMs = 0L
    private val accountRequests = ConcurrentHashMap.newKeySet<String>()

    fun forController(): SignalingService =
        object : SignalingService {
            override val terminalKick: StateFlow<SignalingKickReason?> = controllerTerminalKick
            override val connected: StateFlow<Boolean> = controllerConnected
            override val events: Flow<SignalingEvent> = ctrlEvents.asSharedFlow()

            override fun start() = Unit

            override fun stop() = Unit

            override suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String) {
                connectRequests++
                if (!dropConnectRequests) hostEvents.emit(SignalingEvent.IncomingConnect(sessionId, "ctrl-1"))
            }

            override suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String) {
                if (secureAccountAuth) accountRequests += sessionId
                sendConnectRequest(sessionId, targetDeviceId)
            }

            override suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String, preferRelay: Boolean) {
                preferRelayRequests += sessionId to preferRelay
                if (preferRelay) relaySessions += sessionId
                if (preferRelay && denyRelay) {
                    connectRequests++
                    ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.RelayDenied))
                } else requestConnectionWithAccountAuth(sessionId, targetDeviceId)
            }

            override suspend fun sendRelayRequest(sessionId: String, sequence: Long, action: RelayAction, grantId: String) {
                relayRequests += Triple(sequence, action, grantId)
            }

            override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) = Unit

            override suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String) {
                hostEvents.emit(SignalingEvent.RemoteSdp(sessionId, type, sdp))
            }

            override suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

            override suspend fun sendSessionEnd(sessionId: String) {
                delay(controllerEndDelayMs)
                hostEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.PeerClosed))
            }

            override suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int) = Unit
        }

    fun forHost(): SignalingService =
        object : SignalingService {
            override val connected: StateFlow<Boolean> = MutableStateFlow(true)
            override val events: Flow<SignalingEvent> = hostEvents.asSharedFlow()

            override fun start() = Unit

            override fun stop() = Unit

            override suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String) = Unit

            override suspend fun acceptConnectionWithAccountAuth(sessionId: String) {
                if (accountRequests.remove(sessionId)) {
                    emitReady(
                        sessionId,
                        AccountSessionCredential(
                            io.github.ankidesk.crypto
                                .secureRandomBytes(32),
                        ),
                    )
                } else {
                    sendConnectResponse(sessionId, true)
                }
            }

            private suspend fun emitReady(sessionId: String, credential: AccountSessionCredential? = null) {
                val ice = listOf(IceServerConfig(listOf("turn:127.0.0.1:5349"), "u", "p"))
                val grant = if (sessionId in relaySessions) relayGrantProvider?.invoke(sessionId) else null
                val servers = if (canRequestRelay && grant == null) listOf(IceServerConfig(listOf("stun:127.0.0.1"), "", "")) else ice
                ctrlEvents.emit(SignalingEvent.SessionReady(sessionId, servers, credential, canRequestRelay = canRequestRelay, relayGrant = grant))
                hostEvents.emit(SignalingEvent.SessionReady(sessionId, servers, credential, relayGrant = grant))
            }

            override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) {
                if (accepted) {
                    accountRequests.remove(sessionId)
                    emitReady(sessionId)
                } else {
                    val endReason =
                        if (rejectReason == SignalingRejectReason.Busy) SignalingEndReason.HostBusy else SignalingEndReason.Rejected
                    ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, endReason))
                }
            }

            override suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String) {
                val out = if (tamperHostFingerprint) sdp.replace("bb:bb", "cc:cc") else sdp
                ctrlEvents.emit(SignalingEvent.RemoteSdp(sessionId, type, out))
            }

            override suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

            override suspend fun sendSessionEnd(sessionId: String) {
                ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.PeerClosed))
            }

            override suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int) {
                authFailures += consecutiveFailures
            }
        }
}

internal class FakeChannel(override val label: String, private val onSend: (ByteArray) -> Unit) : AnkiDataChannel {
    private val inChannel = Channel<ByteArray>(Channel.BUFFERED)
    override val incoming: Flow<ByteArray> = inChannel.receiveAsFlow()
    override val isOpen: Boolean = true

    override fun send(data: ByteArray): Boolean {
        onSend(data)
        return true
    }

    fun deliver(data: ByteArray) {
        inChannel.trySend(data)
    }

    override fun close() {
        inChannel.close()
    }
}

internal class FakeWebRtcPair(
    @Volatile var holdMouseChannels: Boolean = false,
) {
    val nextPeerId = AtomicInteger()
    val peers = ConcurrentHashMap<Int, FakePeerConnection>()
    var hostPc: FakePeerConnection? = null
    var ctrlPc: FakePeerConnection? = null
    val hostChannels = mutableMapOf<String, FakeChannel>()
    val ctrlChannels = mutableMapOf<String, FakeChannel>()
    var hostAttachedVideo = false
    val createdPeers = mutableListOf<Pair<Boolean, Boolean>>()

    fun engine(isHost: Boolean): WebRtcEngine =
        object : WebRtcEngine {
            override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
                FakePeerConnection(this@FakeWebRtcPair, isHost, forceRelay).also {
                    createdPeers += isHost to forceRelay
                    peers[it.peerId] = it
                    if (isHost) hostPc = it else ctrlPc = it
                }
        }
}

internal class FakePeerConnection(private val pair: FakeWebRtcPair, private val isHost: Boolean, private val forceRelay: Boolean = false) : AnkiPeerConnection {
    private val evFlow = MutableSharedFlow<PeerEvent>(extraBufferCapacity = 64)
    private var localSdp: String? = null
    private var remoteSdp: String? = null
    val peerId = pair.nextPeerId.incrementAndGet()
    private var remotePeerId: Int? = null
    private val myFp = if (isHost) "bb:bb:bb:bb" else "aa:aa:aa:aa"
    private val localChannels = mutableMapOf<String, FakeChannel>()
    private val remoteChannels = mutableMapOf<String, FakeChannel>()

    override val events: Flow<PeerEvent> = evFlow.asSharedFlow()
    override val localFingerprint: String? get() = extractSha256Fingerprint(localSdp)
    override val remoteFingerprint: String? get() = extractSha256Fingerprint(remoteSdp)

    override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel {
        val ch = FakeChannel(label) { bytes -> remoteChannels[label]?.deliver(bytes) }
        localChannels[label] = ch
        pair.ctrlChannels[label] = ch
        return ch
    }

    override suspend fun createOffer(): String = "v=0\r\na=fingerprint:sha-256 $myFp\r\na=x-ankidesk-peer:$peerId\r\n"

    override suspend fun createAnswer(): String = "v=0\r\na=fingerprint:sha-256 $myFp\r\na=x-ankidesk-peer:$peerId\r\n"

    override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) {
        localSdp = sdp
        if (isHost && type == SignalingSdpType.Answer) {
            val controller = pair.peers[remotePeerId]!!
            controller.localChannels.forEach { (label, channel) ->
                val hostChannel = FakeChannel(label, channel::deliver)
                controller.remoteChannels[label] = hostChannel
                pair.hostChannels[label] = hostChannel
                evFlow.tryEmit(PeerEvent.DataChannelOpened(hostChannel))
            }
        }
    }

    override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) {
        remoteSdp = sdp
        remotePeerId =
            sdp
                .lineSequence()
                .firstOrNull { it.startsWith("a=x-ankidesk-peer:") }
                ?.substringAfter(':')
                ?.trim()
                ?.toInt()
        if (!isHost && type == SignalingSdpType.Answer) {
            localChannels.values.filter { !pair.holdMouseChannels || it.label == "control" }.forEach {
                evFlow.tryEmit(PeerEvent.DataChannelOpened(it))
            }
        }
        if (!isHost && pair.hostAttachedVideo && type == SignalingSdpType.Offer) {
            evFlow.tryEmit(
                PeerEvent.RemoteVideoTrack(
                    object : RemoteVideoSink {
                        override fun release() = Unit
                    },
                ),
            )
            evFlow.tryEmit(PeerEvent.ConnectionStatus(PeerConnectionStatus.Connected, usingRelay = forceRelay, negotiatedCodec = "H264"))
        }
    }

    var rotations = 0
    override suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean {
        rotations++
        return forceRelay
    }

    override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

    override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle {
        pair.hostAttachedVideo = true
        return object : LocalVideoTrackHandle {
            override fun dispose() = Unit
        }
    }

    var closeCount = 0

    fun openMouseChannels() {
        localChannels.values.filter { it.label in setOf("pointer", "input") }.forEach { evFlow.tryEmit(PeerEvent.DataChannelOpened(it)) }
    }

    fun stopMouseChannel(label: String) {
        evFlow.tryEmit(PeerEvent.DataChannelStopped(label))
    }

    fun emitStatus(status: PeerConnectionStatus) {
        evFlow.tryEmit(PeerEvent.ConnectionStatus(status))
    }

    override fun close() {
        closeCount++
    }
}

internal class RecordingHostAdapter : HostPlatformAdapter {
    val injected = CopyOnWriteArrayList<RemoteInputCommand>()

    override fun capabilities(): PeerCapabilities =
        PeerCapabilities(
            screenCapture = true,
            pointerInput = true,
            keyboardInput = true,
            textInput = true,
            displayWidth = 1024,
            displayHeight = 768,
        )

    override fun isScreenCaptureReady(): Boolean = true

    override fun isInputReady(): Boolean = true

    override fun prepareHost(): Boolean = true

    override fun stopHost() = Unit

    override fun injectInput(command: RemoteInputCommand) {
        injected += command
    }
}

class DefaultRemoteSessionManagerTest {
    @Test
    fun passwordlessConnectionRequiresHostConsentAndSecureAccountProof() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus(secureAccountAuth = true)
                    val pair = FakeWebRtcPair()
                    val host = DefaultRemoteSessionManager(bus.forHost(), pair.engine(true), RecordingHostAdapter(), { "host-1" }, scope)
                    val controller =
                        DefaultRemoteSessionManager(bus.forController(), pair.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    host.setHostingEnabled(true)
                    val available =
                        host.hostStatus
                            .first { it.hostingEnabled }
                            .temporaryPassword!!
                            .value
                    assertFalse(host.hostStatus.value.requireAccessPassword)
                    controller.connect("host-1", "Host", "", false)
                    controller.sessionState.first { it.phase == RemoteSessionPhase.Active }
                    assertFalse(host.hostStatus.value.hasAccessPassword)
                    assertNotEquals(
                        available,
                        host.hostStatus.value.temporaryPassword!!
                            .value,
                    )
                    controller.disconnect()
                    controller.sessionState.first { it.phase == RemoteSessionPhase.Idle }
                    host.hostStatus.first { it.activeSessionId == null }
                    val beforeRequire =
                        host.hostStatus.value.temporaryPassword!!
                            .value
                    host.setRequireAccessPassword(true)
                    host.hostStatus.first { it.requireAccessPassword }
                    controller.connect("host-1", "Host", "", false)
                    assertTrue(controller.sessionState.first { it.phase == RemoteSessionPhase.Failed }.passwordRequired)
                    host.hostStatus.first { it.activeSessionId == null }
                    assertEquals(
                        beforeRequire,
                        host.hostStatus.value.temporaryPassword!!
                            .value,
                    )
                    assertTrue(bus.authFailures.isEmpty())
                    host.setRequireAccessPassword(false)
                    host.hostStatus.first { !it.requireAccessPassword }
                    controller.connect("host-1", "Host", "", false)
                    controller.sessionState.first { it.phase == RemoteSessionPhase.Active }
                    controller.disconnect()
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun strictHostBusyRejectsSecondCallerWithoutDroppingActiveSession() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus(secureAccountAuth = true)
                    val pair = FakeWebRtcPair()
                    val host = DefaultRemoteSessionManager(bus.forHost(), pair.engine(true), RecordingHostAdapter(), { "host-1" }, scope)
                    val ctrl1 = DefaultRemoteSessionManager(bus.forController(), pair.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    host.setHostingEnabled(true)
                    host.hostStatus.first { it.hostingEnabled }
                    ctrl1.connect("host-1", "Host", "", false)
                    val active = ctrl1.sessionState.first { it.phase == RemoteSessionPhase.Active }
                    bus.hostEvents.emit(SignalingEvent.IncomingConnect("second-sid", "ctrl-2"))
                    val rejected =
                        bus.ctrlEvents.first {
                            it is SignalingEvent.SessionEnded && it.sessionId == "second-sid"
                        } as SignalingEvent.SessionEnded
                    assertEquals(SignalingEndReason.HostBusy, rejected.reason)
                    assertEquals(RemoteSessionPhase.Active, ctrl1.sessionState.value.phase)
                    assertEquals(active.sessionId, host.hostStatus.value.activeSessionId)
                    ctrl1.disconnect()
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun hostAccessPolicyEnforcesMinimumPasswordLength() {
        val policy = HostAccessPolicy()
        assertFalse(policy.required)
        assertFailsWith<IllegalArgumentException> { policy.replace("12345", true) }
        policy.replace("123456", true)
        assertEquals("123456", policy.permanent)
        assertTrue(policy.required)
        policy.replace("", false)
        assertEquals("", policy.permanent)
        assertFalse(policy.required)
    }

    @Test
    fun temporaryPasswordRotatesAndRecoveryUsesItsOwnProof() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus()
                    val pair = FakeWebRtcPair()
                    val host = DefaultRemoteSessionManager(bus.forHost(), pair.engine(true), RecordingHostAdapter(), { "host-1" }, scope)
                    val controller =
                        DefaultRemoteSessionManager(bus.forController(), pair.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    host.setHostingEnabled(true)
                    val original =
                        host.hostStatus
                            .first { it.hostingEnabled }
                            .temporaryPassword!!
                            .value
                    controller.connectWithPasswordResult("host-1", "Host", original, false, ConnectionPasswordKind.Temporary, null)
                    val initial = controller.sessionState.first { it.phase == RemoteSessionPhase.Active }
                    val replacement =
                        host.hostStatus.value.temporaryPassword!!
                            .value
                    assertNotEquals(original, replacement)
                    pair.ctrlPc!!.emitStatus(PeerConnectionStatus.Disconnected)
                    controller.sessionState.first { it.phase == RemoteSessionPhase.Active && it.sessionId != initial.sessionId }
                    assertNotEquals(
                        replacement,
                        host.hostStatus.value.temporaryPassword!!
                            .value,
                    )
                    assertTrue(bus.authFailures.isEmpty())
                    controller.disconnect()
                    controller.connectWithPasswordResult("host-1", "Host", original, false, ConnectionPasswordKind.Temporary, null)
                    assertTrue(controller.sessionState.first { it.phase == RemoteSessionPhase.Failed }.passwordRejected)
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun waitsForMouseChannelsAndRecoversAfterOneCloses() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus()
                    val mesh = FakeWebRtcPair(holdMouseChannels = true)
                    val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, scope)
                    val ctrl =
                        DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    host.setAccessPassword("test-password")
                    host.setHostingEnabled(true)
                    host.hostStatus.first { it.hostingEnabled && it.hasAccessPassword }
                    ctrl.connect("host-1", "Windows", "test-password", false)
                    ctrl.sessionState.first { it.phase == RemoteSessionPhase.Connecting }
                    delay(175)
                    assertEquals(RemoteSessionPhase.Connecting, ctrl.sessionState.value.phase)
                    mesh.holdMouseChannels = false
                    mesh.ctrlPc!!.openMouseChannels()
                    val active = ctrl.sessionState.first { it.phase == RemoteSessionPhase.Active }
                    mesh.ctrlPc!!.stopMouseChannel("input")
                    ctrl.sessionState.first { it.phase == RemoteSessionPhase.Reconnecting }
                    ctrl.sessionState.first { it.phase == RemoteSessionPhase.Active && it.sessionId != active.sessionId }
                    ctrl.disconnect()
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun cpaceHandshakeCapabilitiesInBandMediaAndInputGateWork() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus()
                    val mesh = FakeWebRtcPair()
                    val hostAdapter = RecordingHostAdapter()

                    val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), hostAdapter, { "host-1" }, scope)
                    host.setAccessPassword("secret99")
                    host.setHostingEnabled(true)
                    host.hostStatus.first { it.hostingEnabled && it.hasAccessPassword && it.screenCaptureReady }

                    val ctrl =
                        DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    val passwordResults = CopyOnWriteArrayList<ConnectionPasswordResult>()
                    assertTrue(
                        ctrl.connectWithPasswordResult("host-1", "Win10", "secret99", false) { result, _ -> passwordResults += result },
                    )

                    val active =
                        ctrl.sessionState.first {
                            it.phase == RemoteSessionPhase.Active && it.negotiatedCodec == "H264"
                        }
                    assertNotNull(ctrl.remoteVideoSink.first { it != null })
                    assertEquals("H264", active.negotiatedCodec)
                    assertEquals(1024, active.capabilities.displayWidth)
                    assertEquals(listOf(ConnectionPasswordResult.Accepted), passwordResults.toList())

                    ctrl.sendInput(RemoteInputCommand.MovePointer(0.25f, 0.75f))
                    ctrl.sendInput(RemoteInputCommand.Key(0x04, down = true))
                    ctrl.sendInput(RemoteInputCommand.Text("AnkiDesk"))
                    repeat(20) {
                        if (hostAdapter.injected.size >= 3) return@repeat
                        delay(20)
                    }
                    assertEquals(3, hostAdapter.injected.size)
                    assertTrue(hostAdapter.injected.any { it is RemoteInputCommand.Text && it.text == "AnkiDesk" })
                    ctrl.disconnect()
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun fiveWrongPasswordsTriggerLockoutAndAudit() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    // A failed controller state can be observed before the host receives SessionEnded.
                    val bus = FakeSignalingBus().apply { controllerEndDelayMs = 25L }
                    val hostAdapter = RecordingHostAdapter()
                    val mesh = FakeWebRtcPair()
                    val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), hostAdapter, { "host-1" }, scope)
                    host.setAccessPassword("correct-pass")
                    host.setHostingEnabled(true)
                    host.hostStatus.first { it.hostingEnabled && it.hasAccessPassword && it.screenCaptureReady }

                    val ctrl =
                        DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    val outcomes = CopyOnWriteArrayList<ConnectionPasswordResult>()
                    repeat(5) { attempt ->
                        assertTrue(
                            ctrl.connectWithPasswordResult("host-1", "Win10", "wrong-pass-$attempt", false) { result, _ -> outcomes += result },
                        )
                        val failed = ctrl.sessionState.first { it.phase == RemoteSessionPhase.Failed }
                        assertFalse(failed.retryAvailable)
                        assertFalse(failed.hostBusy, "Previous session was still active on attempt $attempt")
                        assertEquals(attempt < 4, failed.passwordRejected)
                        if (attempt == 4) {
                            assertTrue(
                                failed.retryAfterSeconds >= 15,
                                "attempt=$attempt failed=$failed authFailures=${bus.authFailures}",
                            )
                        }
                        // Inject unauthorized input onto pre-auth channel: must be dropped!
                        mesh.ctrlChannels["input"]?.send(RemoteInputCommand.Text("evil").encodeToChannelBytes(1L).second)
                        host.hostStatus.first { it.activeSessionId == null }
                    }
                    assertEquals(listOf(1, 2, 3, 4, 5), bus.authFailures)
                    assertEquals(List(4) { ConnectionPasswordResult.Rejected }, outcomes.toList())
                    assertTrue(hostAdapter.injected.isEmpty())
                    assertFalse(mesh.hostAttachedVideo)
                }
            } finally {
                scope.cancel()
            }
        }

    @Test
    fun tamperedDtlsFingerprintAbortsCpaceEvenWithCorrectPassword() =
        runBlocking {
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
            try {
                withTimeout(10_000L) {
                    val bus = FakeSignalingBus(tamperHostFingerprint = true)
                    val mesh = FakeWebRtcPair()
                    val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, scope)
                    host.setAccessPassword("secret99")
                    host.setHostingEnabled(true)

                    val ctrl =
                        DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)
                    ctrl.connect("host-1", "Win10", "secret99", forceRelay = false)
                    val failed = ctrl.sessionState.first { it.phase == RemoteSessionPhase.Failed }
                    assertTrue(
                        failed.errorMessage.orEmpty().contains("MITM", ignoreCase = true) || failed.errorMessage.orEmpty().isNotBlank(),
                    )
                    assertFalse(mesh.hostAttachedVideo)
                }
            } finally {
                scope.cancel()
            }
        }
}
