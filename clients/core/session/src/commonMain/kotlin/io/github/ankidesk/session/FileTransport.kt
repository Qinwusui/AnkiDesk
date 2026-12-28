package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.ReceiveChannel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.buffer
import kotlinx.coroutines.flow.filterIsInstance
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.produceIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.crypto.CpaceExchange
import io.github.ankidesk.crypto.CpaceRole
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.WebRtcEngine

private const val FILE_CHANNEL = "file-stream"
private const val MAX_FRAME = 16 * 1024 + 16
private const val MAX_BUFFERED = 512 * 1024L

enum class TransferRoute(val code: Int) {
    Direct(1),
    Turn(2),
    Tls(3),
    ;

    internal fun servers(ice: List<IceServerConfig>): List<IceServerConfig> =
        ice.mapNotNull { config ->
            val urls =
                config.urls.filter {
                    when (this) {
                        Direct -> it.startsWith("stun:")
                        Turn -> it.startsWith("turn:") && !it.contains("transport=tcp")
                        Tls -> it.startsWith("turns:")
                    }
                }
            if (urls.isEmpty()) null else config.copy(urls = urls)
        }
}

class FileAuthenticationFailure(message: String) : Exception(message)

class TransferInterrupted(message: String = "Transfer channel closed") : Exception(message)

interface FileWire {
    suspend fun send(bytes: ByteArray)

    suspend fun receive(): ByteArray
}

private class OpenFileWire(private val channel: AnkiDataChannel, private val packets: ReceiveChannel<ByteArray>) : FileWire {
    override suspend fun send(bytes: ByteArray) {
        currentCoroutineContext().ensureActive()
        require(bytes.size in 1..MAX_FRAME)
        val sent =
            withTimeoutOrNull(30_000) {
                while (channel.isOpen && channel.bufferedBytes >= MAX_BUFFERED) delay(5)
                channel.isOpen && channel.send(bytes)
            }
        if (sent != true) throw TransferInterrupted()
    }

    override suspend fun receive(): ByteArray =
        withTimeoutOrNull(15 * 60_000L) {
            packets.receiveCatching().getOrNull()
        } ?: throw TransferInterrupted()
}

/** A separate data-only lease. Neither accepting signaling nor authenticating grants file access. */
class FileTransport(
    private val signaling: SignalingService,
    private val engine: WebRtcEngine,
    private val localId: () -> String?,
    private val proxyActive: () -> Boolean = { false },
) {
    val invites: Flow<SignalingEvent.IncomingConnect> = signaling.events.filterIsInstance()
    val connected get() = signaling.connected.value && signaling.terminalKick.value == null

    suspend fun busy(invite: SignalingEvent.IncomingConnect) {
        signaling.sendConnectResponse(invite.sessionId, false, SignalingRejectReason.Busy)
    }

    suspend fun send(peerId: String, onRoute: (TransferRoute) -> Unit, use: suspend (FileWire) -> Unit) =
        sendTarget(peerId = peerId, connectCode = "", onRoute = onRoute, use = use)

    suspend fun sendByCode(connectCode: String, onRoute: (TransferRoute) -> Unit, use: suspend (FileWire) -> Unit) =
        sendTarget(peerId = "", connectCode = connectCode, onRoute = onRoute, use = use)

    private suspend fun sendTarget(
        peerId: String,
        connectCode: String,
        onRoute: (TransferRoute) -> Unit,
        use: suspend (FileWire) -> Unit,
    ) {
        if (proxyActive()) throw TransferInterrupted("File transfer requires a direct connection; disable the proxy first")
        onRoute(TransferRoute.Direct)
        var authenticated = false
        try {
            open(randomUuidV4(), peerId, connectCode, TransferRoute.Direct, true) {
                authenticated = true
                use(it)
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (authenticated || e is FileAuthenticationFailure) throw e
            throw TransferInterrupted(e.message ?: "Direct file connection unavailable")
        }
    }

    suspend fun receive(invite: SignalingEvent.IncomingConnect, use: suspend (FileWire) -> Unit) {
        if (invite.transferRoute != TransferRoute.Direct.code || proxyActive()) {
            signaling.sendConnectResponse(invite.sessionId, false, SignalingRejectReason.Declined)
            throw TransferInterrupted("File transfer is direct-only and unavailable through a proxy")
        }
        val route = TransferRoute.Direct
        open(invite.sessionId, invite.controllerDeviceId, "", route, false, use)
    }

    private suspend fun open(
        sid: String,
        peerId: String,
        connectCode: String,
        route: TransferRoute,
        sender: Boolean,
        use: suspend (FileWire) -> Unit,
    ) {
        check(route == TransferRoute.Direct && !proxyActive()) { "File transfer requires a direct connection" }
        val local = requireNotNull(localId())
        require(connectCode.isNotBlank() || (peerId != local && peerId.isNotBlank()))
        if (!connected) throw TransferInterrupted()
        try {
            coroutineScope {
                // Subscribe before the request: a fast answer may immediately be followed by SDP/ICE.
                val ready = CompletableDeferred<SignalingEvent.SessionReady>()
                val events = Channel<SignalingEvent>(128)
                val watch =
                    launch(start = CoroutineStart.UNDISPATCHED) {
                        signaling.events.collect { event ->
                            when {
                                event is SignalingEvent.SessionReady && event.sessionId == sid -> {
                                    ready.complete(event)
                                }

                                event is SignalingEvent.SessionEnded && event.sessionId == sid -> {
                                    if (!ready.isCompleted) {
                                        ready.completeExceptionally(SessionEndedException(event.reason))
                                    } else {
                                        throw TransferInterrupted()
                                    }
                                }

                                event is SignalingEvent.RemoteSdp && event.sessionId == sid -> {
                                    events.send(event)
                                }

                                event is SignalingEvent.RemoteIce && event.sessionId == sid -> {
                                    events.send(event)
                                }

                                event is SignalingEvent.Kicked && signaling.terminalKick.value != null -> {
                                    throw TransferInterrupted()
                                }
                            }
                        }
                    }
                val offline =
                    launch {
                        signaling.connected.first { !it }
                        throw TransferInterrupted()
                    }
                try {
                    when {
                        sender && connectCode.isNotBlank() -> signaling.requestFileTransferByCode(sid, connectCode, route.code)
                        sender -> signaling.requestFileTransfer(sid, peerId, route.code)
                        else -> signaling.acceptConnectionWithAccountAuth(sid)
                    }
                    val grant = withTimeoutOrNull(12_000) { ready.await() } ?: throw TransferInterrupted("Signaling timeout")
                    val resolvedPeer = grant.peerDeviceId.ifBlank { peerId }
                    require(resolvedPeer != local && resolvedPeer.isNotBlank())
                    val secret = grant.accountCredential?.bytes ?: throw FileAuthenticationFailure("WSS account proof required")
                    try {
                        if (proxyActive() || grant.relayGrant != null) throw TransferInterrupted("File transfer cannot use a relay or bypass a proxy")
                        if (grant.transferRoute != route.code) throw FileAuthenticationFailure("Wrong file route")
                        val servers = route.servers(grant.iceServers)
                        if (route != TransferRoute.Direct && servers.isEmpty()) throw TransferInterrupted("Relay unavailable")
                        val pc = engine.createPeerConnection(servers, route != TransferRoute.Direct)
                        try {
                            serve(pc, sid, route, sender, events) { wire ->
                                withTimeoutOrNull(12_000) {
                                    authenticateFileWire(wire, pc, sid, sender, local, resolvedPeer, secret)
                                } ?: throw TransferInterrupted("File authentication timeout")
                                use(wire)
                            }
                        } finally {
                            pc.close()
                        }
                    } finally {
                        secret.fill(0)
                    }
                } finally {
                    watch.cancel()
                    offline.cancel()
                    events.cancel()
                }
            }
        } finally {
            withContext(NonCancellable) { withTimeoutOrNull(1_500) { runCatchingNonCancel { signaling.sendSessionEnd(sid) } } }
        }
    }

    private suspend fun serve(
        pc: AnkiPeerConnection,
        sid: String,
        route: TransferRoute,
        sender: Boolean,
        signals: ReceiveChannel<SignalingEvent>,
        use: suspend (FileWire) -> Unit,
    ) = coroutineScope {
        val opened = CompletableDeferred<AnkiDataChannel>()
        val receiver = launch { receiveDescriptions(signals, pc, sender, sid) }
        val proxyWatch = launch {
            while (true) {
                if (proxyActive()) {
                    pc.close()
                    throw TransferInterrupted("File transfer stopped because a proxy is active")
                }
                delay(100)
            }
        }
        val observer =
            launch(start = CoroutineStart.UNDISPATCHED) {
                var disconnected: Job? = null
                pc.events.collect { event ->
                    if (proxyActive()) throw TransferInterrupted("File transfer stopped because a proxy is active")
                    when (event) {
                        is PeerEvent.DataChannelOpened -> {
                            if (event.channel.label != FILE_CHANNEL || !opened.complete(event.channel)) throw TransferInterrupted()
                        }

                        is PeerEvent.IceCandidateDiscovered -> {
                            signaling.sendIce(sid, event.candidate, event.sdpMid, event.sdpMLineIndex)
                        }

                        is PeerEvent.DataChannelStopped -> {
                            throw TransferInterrupted()
                        }

                        is PeerEvent.RemoteVideoTrack -> {
                            event.sink.release()
                            throw FileAuthenticationFailure("Unexpected video track")
                        }

                        is PeerEvent.ConnectionStatus -> {
                            if (event.usingRelay) throw TransferInterrupted("File transfer cannot use a relay")
                            when (event.status) {
                                PeerConnectionStatus.Failed, PeerConnectionStatus.Closed -> {
                                    throw TransferInterrupted()
                                }

                                PeerConnectionStatus.Disconnected -> {
                                    if (disconnected ==
                                        null
                                    ) {
                                        disconnected =
                                            launch {
                                                delay(5_000)
                                                throw TransferInterrupted()
                                            }
                                    }
                                }

                                PeerConnectionStatus.Connected -> {
                                    disconnected?.cancel()
                                    disconnected = null
                                }

                                else -> {
                                    Unit
                                }
                            }
                        }
                    }
                }
            }
        try {
            val channel =
                withTimeoutOrNull(if (route == TransferRoute.Direct) 6_000L else 14_000L) {
                    if (sender) {
                        pc.createDataChannel(FILE_CHANNEL, ordered = true)
                        val offer = pc.createOffer()
                        pc.setLocalDescription(SignalingSdpType.Offer, offer)
                        signaling.sendSdp(sid, SignalingSdpType.Offer, offer)
                    }
                    opened.await()
                } ?: throw TransferInterrupted("ICE timeout")
            val packets = channel.incoming.buffer(32).produceIn(this)
            try {
                use(OpenFileWire(channel, packets))
            } finally {
                packets.cancel()
            }
        } finally {
            observer.cancel()
            receiver.cancel()
            proxyWatch.cancel()
        }
    }

    private suspend fun receiveDescriptions(events: ReceiveChannel<SignalingEvent>, pc: AnkiPeerConnection, sender: Boolean, sid: String) {
        var described = false
        val early = mutableListOf<SignalingEvent.RemoteIce>()

        fun add(ice: SignalingEvent.RemoteIce) = pc.addIceCandidate(ice.candidate, ice.sdpMid, ice.sdpMLineIndex)
        for (event in events) {
            when (event) {
                is SignalingEvent.RemoteSdp -> {
                    require(!described && event.type == if (sender) SignalingSdpType.Answer else SignalingSdpType.Offer)
                    require(
                        event.sdp
                            .lineSequence()
                            .filter { it.startsWith("m=") }
                            .all { it.startsWith("m=application ") },
                    )
                    pc.setRemoteDescription(event.type, event.sdp)
                    described = true
                    early.forEach(::add)
                    if (!sender) {
                        val answer = pc.createAnswer()
                        pc.setLocalDescription(SignalingSdpType.Answer, answer)
                        signaling.sendSdp(sid, SignalingSdpType.Answer, answer)
                    }
                }

                is SignalingEvent.RemoteIce -> {
                    if (described) {
                        add(event)
                    } else {
                        require(early.size < 128)
                        early += event
                    }
                }

                else -> {
                    Unit
                }
            }
        }
    }
}

private suspend fun authenticateFileWire(
    wire: FileWire,
    pc: AnkiPeerConnection,
    sessionId: String,
    sender: Boolean,
    local: String,
    other: String,
    secret: ByteArray,
) {
    val mine = requireNotNull(pc.localFingerprint)
    val theirs = requireNotNull(pc.remoteFingerprint)
    val sid = "file-stream:$sessionId"
    val ci =
        if (sender) {
            CpaceSessionAuth.buildChannelIdentifier(sid, local, other, mine, theirs)
        } else {
            CpaceSessionAuth.buildChannelIdentifier(sid, other, local, theirs, mine)
        }
    val exchange =
        try {
            CpaceExchange.start(secret, ci, sid.encodeToByteArray())
        } finally {
            secret.fill(0)
        }
    wire.send(exchange.share)
    val role = if (sender) CpaceRole.Initiator else CpaceRole.Responder
    val key = exchange.finish(role, byteArrayOf(), wire.receive(), byteArrayOf())
    try {
        val first = CpaceSessionAuth.deriveInitiatorMac(key, ci)
        val second = CpaceSessionAuth.deriveResponderMac(key, ci)
        wire.send(if (sender) first else second)
        if (!CpaceSessionAuth.constantTimeEquals(
                if (sender) second else first,
                wire.receive(),
            )
        ) {
            throw FileAuthenticationFailure("Invalid file proof")
        }
    } finally {
        key.fill(0)
    }
}
