package io.github.ankidesk.webrtc

import android.content.Context
import android.util.Log
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.suspendCancellableCoroutine
import org.webrtc.CandidatePairChangeEvent
import org.webrtc.DataChannel
import org.webrtc.DefaultVideoDecoderFactory
import org.webrtc.DefaultVideoEncoderFactory
import org.webrtc.EglBase
import org.webrtc.IceCandidate
import org.webrtc.MediaConstraints
import org.webrtc.MediaStream
import org.webrtc.MediaStreamTrack
import org.webrtc.PeerConnection
import org.webrtc.PeerConnectionFactory
import org.webrtc.RtpCapabilities
import org.webrtc.RTCStatsReport
import org.webrtc.RtpSender
import org.webrtc.RtpReceiver
import org.webrtc.RtpTransceiver
import org.webrtc.SdpObserver
import org.webrtc.SessionDescription
import org.webrtc.VideoSink
import org.webrtc.VideoTrack
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingSdpType
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.coroutines.resume

private const val ANDROID_EVENT_REPLAY = 32
private const val ANDROID_EVENT_BUFFER = 128
private const val TRACK_LOG_INTERVAL = 60
private const val MAX_EXCHANGE_PACKET_BYTES = 16 * 1024 + 16

interface AndroidScreenTrackProvider {
    fun createScreenVideoTrack(
        factory: PeerConnectionFactory,
        eglContext: EglBase.Context,
        fps: Int,
    ): Pair<VideoTrack, LocalVideoTrackHandle>?
}

object AndroidScreenCaptureBridge {
    @Volatile
    var provider: AndroidScreenTrackProvider? = null
}

class AndroidWebRtcEngine(
    context: Context,
    private val proxyProvider: () -> EffectiveProxy = { EffectiveProxy() },
) : WebRtcEngine {
    internal val eglBase: EglBase by lazy { EglBase.create() }
    private val factory: PeerConnectionFactory by lazy {
        PeerConnectionFactory.initialize(
            PeerConnectionFactory.InitializationOptions.builder(context.applicationContext).createInitializationOptions(),
        )
        PeerConnectionFactory
            .builder()
            .setVideoEncoderFactory(DefaultVideoEncoderFactory(eglBase.eglBaseContext, true, true))
            .setVideoDecoderFactory(DefaultVideoDecoderFactory(eglBase.eglBaseContext))
            .createPeerConnectionFactory()
    }

    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection {
        val proxy = proxyProvider()
        val effectiveRelay = forceRelay || proxy.isManualActive ||
            (proxy.isNonDirect && iceServers.any { cfg -> cfg.urls.any(::isTurnUrl) })
        return createWithTurnTls(iceServers, effectiveRelay, proxy) { endpoints ->
            AndroidPeerConnection(factory, eglBase.eglBaseContext, endpoints, effectiveRelay)
        }
    }

    override fun dispose() {
        runCatching { factory.dispose() }
        runCatching { eglBase.release() }
    }
}

class AndroidRemoteVideoSink(val track: VideoTrack, val eglContext: EglBase.Context) : RemoteVideoSink {
    val frameCount = AtomicInteger(0)
    override val decodedFrames: Int get() = frameCount.get()
    val lastWidth = AtomicInteger(0)
    val lastHeight = AtomicInteger(0)

    private val probeSink =
        VideoSink { frame ->
            val w = frame.rotatedWidth
            val h = frame.rotatedHeight
            if (w > 0 && h > 0) {
                lastWidth.set(w)
                lastHeight.set(h)
            }
            val n = frameCount.incrementAndGet()
            if (n == 1 || n % TRACK_LOG_INTERVAL == 0) {
                Log.w("AnkiDeskVideo", "Track decoded frame #$n (${w}x$h)")
            }
        }

    init {
        runCatching { track.setEnabled(true) }
        runCatching { track.addSink(probeSink) }
    }

    override fun release() {
        runCatching { track.removeSink(probeSink) }
    }
}

private class AndroidAnkiDataChannel(
    private val raw: DataChannel,
    private val onOpened: (AndroidAnkiDataChannel) -> Unit,
    private val onStopped: (String) -> Unit,
) : AnkiDataChannel {
    override val label: String = raw.label()
    private val incomingChannel = Channel<ByteArray>(if (label == "pointer") Channel.CONFLATED else Channel.BUFFERED)
    private val openFlag = AtomicBoolean(raw.state() == DataChannel.State.OPEN)
    private val closed = AtomicBoolean(false)
    private val notifiedOpen = AtomicBoolean(false)
    private val notifiedStop = AtomicBoolean(false)

    override val incoming: Flow<ByteArray> = incomingChannel.receiveAsFlow()
    override val bufferedBytes: Long
        @Synchronized get() = if (closed.get()) 0L else runCatching { raw.bufferedAmount() }.getOrDefault(0L)
    override val isOpen: Boolean
        @Synchronized get() = !closed.get() && openFlag.get() && runCatching { raw.state() == DataChannel.State.OPEN }.getOrDefault(false)

    init {
        raw.registerObserver(
            object : DataChannel.Observer {
                override fun onBufferedAmountChange(previousAmount: Long) = Unit

                override fun onStateChange() {
                    val state = raw.state()
                    val opened = state == DataChannel.State.OPEN
                    openFlag.set(opened)
                    if (opened && notifiedOpen.compareAndSet(false, true)) onOpened(this@AndroidAnkiDataChannel)
                    if (state == DataChannel.State.CLOSING || state == DataChannel.State.CLOSED) reportStop()
                }

                override fun onMessage(buffer: DataChannel.Buffer) {
                    if ((label == "exchange-v1" || label == "file-stream") && buffer.data.remaining() > MAX_EXCHANGE_PACKET_BYTES) {
                        incomingChannel.close()
                        reportStop()
                        return
                    }
                    val bytes = ByteArray(buffer.data.remaining())
                    buffer.data.get(bytes)
                    val result = incomingChannel.trySend(bytes)
                    if (result.isFailure && !result.isClosed) reportStop()
                }
            },
        )
        if (raw.state() == DataChannel.State.OPEN && notifiedOpen.compareAndSet(false, true)) {
            onOpened(this)
        }
    }

    @Synchronized
    override fun send(data: ByteArray): Boolean =
        !closed.get() &&
            runCatching {
                val direct = ByteBuffer.allocateDirect(data.size)
                direct.put(data)
                direct.flip()
                raw.send(DataChannel.Buffer(direct, true))
            }.getOrDefault(false)

    private fun reportStop() {
        if (label == "exchange-v1" || label == "file-stream") incomingChannel.close()
        if (notifiedStop.compareAndSet(false, true)) onStopped(label)
    }

    @Synchronized
    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        notifiedStop.set(true)
        openFlag.set(false)
        incomingChannel.close()
        runCatching { raw.unregisterObserver() }
        runCatching { raw.close() }
        runCatching { raw.dispose() }
    }
}

@Suppress("TooManyFunctions") // Wraps the platform peer connection and its transport stats.
private class AndroidPeerConnection(
    private val factory: PeerConnectionFactory,
    private val eglContext: EglBase.Context,
    iceServers: List<IceServerConfig>,
    private val forceRelay: Boolean,
) : AnkiPeerConnection {
    private val eventsFlow = MutableSharedFlow<PeerEvent>(replay = ANDROID_EVENT_REPLAY, extraBufferCapacity = ANDROID_EVENT_BUFFER)
    private val closed = AtomicBoolean(false)
    private val channels = mutableListOf<AndroidAnkiDataChannel>()
    private val videoHandles = mutableListOf<LocalVideoTrackHandle>()
    // getSenders() disposes prior Java sender wrappers, including addTrack()'s
    // result. Keep our registered senders so capture cleanup stays valid.
    private val videoSenders = mutableListOf<RtpSender>()
    private val limitRelayVideo = forceRelay || iceServers.any { cfg -> cfg.urls.any(::isTurnUrl) }
    private val emittedTrackIds = mutableSetOf<String>()

    @Volatile
    private var localFp: String? = null

    @Volatile
    private var remoteFp: String? = null

    @Volatile
    private var selectedRelay: Boolean = forceRelay

    @Volatile
    private var selectedPairIds: Set<String> = emptySet()

    @Volatile
    private var rotationBaseline: Set<String>? = null

    override val events: Flow<PeerEvent> = eventsFlow.asSharedFlow()
    override val localFingerprint: String?
        get() = localFp ?: extractSha256Fingerprint(runCatching { raw.localDescription?.description }.getOrNull())
    override val remoteFingerprint: String?
        get() = remoteFp ?: extractSha256Fingerprint(runCatching { raw.remoteDescription?.description }.getOrNull())

    private val raw: PeerConnection

    private fun configuration(iceServers: List<IceServerConfig>): PeerConnection.RTCConfiguration {
        val rtcIce =
            iceServers.map { cfg ->
                PeerConnection.IceServer
                    .builder(cfg.urls)
                    .setUsername(cfg.username)
                    .setPassword(cfg.credential)
                    .createIceServer()
            }
        return PeerConnection.RTCConfiguration(rtcIce).apply {
            sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN
            bundlePolicy = PeerConnection.BundlePolicy.MAXBUNDLE
            iceTransportsType =
                if (forceRelay) PeerConnection.IceTransportsType.RELAY else PeerConnection.IceTransportsType.ALL
        }
    }

    init {
        val created =
            factory.createPeerConnection(
                configuration(iceServers),
                object : NoopAndroidPeerObserver() {
                    override fun onIceCandidate(candidate: IceCandidate) {
                        val sdp = candidate.sdp.orEmpty()
                        val sdpMid = candidate.sdpMid.orEmpty()
                        eventsFlow.tryEmit(PeerEvent.IceCandidateDiscovered(sdp, sdpMid, candidate.sdpMLineIndex))
                    }

                    override fun onDataChannel(dataChannel: DataChannel) {
                        wrapDataChannel(dataChannel)
                    }

                    // Unified Plan reports both callbacks. Only onTrack has a negotiated MID.
                    override fun onAddTrack(receiver: RtpReceiver, mediaStreams: Array<out MediaStream>) = Unit

                    override fun onTrack(transceiver: RtpTransceiver) {
                        val track = transceiver.receiver?.track()
                        if (track is VideoTrack && synchronized(emittedTrackIds) { emittedTrackIds.add(track.id()) }) {
                            Log.w("AnkiDeskVideo", "Remote video track attached id=${track.id()}")
                            val sink = AndroidRemoteVideoSink(track, eglContext)
                            if (!eventsFlow.tryEmit(PeerEvent.RemoteVideoTrack(sink, transceiver.mid))) sink.release()
                            emitConnectedStats()
                        }
                    }

                    override fun onConnectionChange(newState: PeerConnection.PeerConnectionState) {
                        val mapped = newState.toDomain()
                        if (mapped == PeerConnectionStatus.Connected) {
                            emitConnectedStats()
                        } else {
                            eventsFlow.tryEmit(PeerEvent.ConnectionStatus(mapped, usingRelay = selectedRelay))
                        }
                    }

                    override fun onSelectedCandidatePairChanged(event: CandidatePairChangeEvent) {
                        val isRelay =
                            event.local?.sdp?.contains("typ relay", ignoreCase = true) == true ||
                                event.remote?.sdp?.contains("typ relay", ignoreCase = true) == true
                        selectedRelay = isRelay
                        emitConnectedStats()
                    }
                },
            )
        raw = requireNotNull(created) { "PeerConnectionFactory.createPeerConnection returned null" }
    }

    override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel {
        val init =
            DataChannel.Init().apply {
                this.ordered = ordered
                if (maxRetransmits != null) {
                    this.maxRetransmits = maxRetransmits
                }
            }
        val created = requireNotNull(raw.createDataChannel(label, init)) { "createDataChannel($label) returned null" }
        return wrapDataChannel(created)
    }

    private fun wrapDataChannel(channel: DataChannel) =
        AndroidAnkiDataChannel(
            channel,
            onOpened = { eventsFlow.tryEmit(PeerEvent.DataChannelOpened(it)) },
            onStopped = { eventsFlow.tryEmit(PeerEvent.DataChannelStopped(it)) },
        ).also { synchronized(channels) { channels += it } }

    override suspend fun createOffer(): String {
        val deferred = CompletableDeferred<SessionDescription>()
        raw.createOffer(
            sdpCreateObserver(deferred),
            MediaConstraints(),
        )
        return deferred.await().description
    }

    override suspend fun createAnswer(): String {
        val deferred = CompletableDeferred<SessionDescription>()
        raw.createAnswer(
            sdpCreateObserver(deferred),
            MediaConstraints(),
        )
        return deferred.await().description
    }

    override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) {
        val deferred = CompletableDeferred<Unit>()
        val rtcType = if (type == SignalingSdpType.Offer) SessionDescription.Type.OFFER else SessionDescription.Type.ANSWER
        localFp = extractSha256Fingerprint(sdp) ?: localFp
        raw.setLocalDescription(sdpSetObserver(deferred) {}, SessionDescription(rtcType, sdp))
        deferred.await()
        enforceRelayVideoLimit()
    }

    override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) {
        val deferred = CompletableDeferred<Unit>()
        val rtcType = if (type == SignalingSdpType.Offer) SessionDescription.Type.OFFER else SessionDescription.Type.ANSWER
        remoteFp = extractSha256Fingerprint(sdp) ?: remoteFp
        raw.setRemoteDescription(sdpSetObserver(deferred) {}, SessionDescription(rtcType, sdp))
        deferred.await()
        enforceRelayVideoLimit()
    }

    override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) {
        raw.addIceCandidate(IceCandidate(sdpMid, sdpMLineIndex, candidate))
    }

    override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle? =
        synchronized(videoHandles) {
            if (closed.get()) return null
            val (track, handle) = AndroidScreenCaptureBridge.provider?.createScreenVideoTrack(factory, eglContext, fps) ?: return null
            if (limitRelayVideo) track.setEnabled(false)
            var attached = false
            var sender: RtpSender? = null
            try {
                sender = raw.addTrack(track, listOf("ankidesk-stream"))
                val registeredSender = sender
                videoSenders += registeredSender
                check(applyRelayVideoLimit()) { "Could not enforce relay video bitrate" }
                if (limitRelayVideo) track.setEnabled(true)
                val registration =
                    object : LocalVideoTrackHandle {
                        private val disposed = AtomicBoolean(false)

                        override fun dispose() {
                            if (!disposed.compareAndSet(false, true)) return
                            synchronized(videoHandles) {
                                runCatching { raw.removeTrack(registeredSender) }
                                videoSenders.remove(registeredSender)
                                handle.dispose()
                                if (!closed.get()) enforceRelayVideoLimit()
                            }
                        }
                    }
                runCatching { preferH264OnVideoTransceivers() }
                    .onFailure { Log.w("AnkiDeskVideo", "Using default video codec order", it) }
                videoHandles += registration
                attached = true
                registration
            } finally {
                if (!attached) {
                    sender?.let {
                        runCatching { raw.removeTrack(it) }
                        videoSenders.remove(it)
                    }
                    handle.dispose()
                }
            }
        }

    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        synchronized(videoHandles) {
            videoHandles.forEach { it.dispose() }
            videoHandles.clear()
        }
        synchronized(channels) {
            channels.forEach { it.close() }
            channels.clear()
        }
        runCatching { raw.close() }
        runCatching { raw.dispose() }
    }

    private fun preferH264OnVideoTransceivers() {
        val caps: RtpCapabilities = factory.getRtpSenderCapabilities(MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO)
        val preferred =
            caps.codecs.filter { it.name.equals("H264", ignoreCase = true) } +
                caps.codecs.filterNot { it.name.equals("H264", ignoreCase = true) }
        if (preferred.isEmpty()) return
        raw.transceivers
            .filter { it.mediaType == MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO }
            .forEach { t -> runCatching { t.setCodecPreferences(preferred) } }
    }

    override suspend fun roundTripTimeMillis(): Int? =
        suspendCancellableCoroutine { continuation ->
            raw.getStats { report ->
                emitConnectedStats(report)
                val stats = report.statsMap
                val transport =
                    stats.values
                        .asSequence()
                        .filter { it.type == "transport" }
                        .map { it.members }
                continuation.resume(selectedIceRoundTripMillis(transport) { stats[it]?.members })
            }
        }

    override suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean =
        synchronized(videoHandles) {
            if (closed.get() || !forceRelay || rotationBaseline != null || selectedPairIds.isEmpty() ||
                servers.none { cfg -> cfg.urls.any(::isTurnUrl) }
            ) return false
            try {
                if (!applyRelayVideoLimit()) return false
                rotationBaseline = selectedPairIds
                if (!raw.setConfiguration(configuration(servers))) return false
                raw.restartIce()
                true
            } catch (_: Exception) {
                false
            }
        }

    private fun enforceRelayVideoLimit() {
        synchronized(videoHandles) {
            if (!runCatching { applyRelayVideoLimit() }.getOrDefault(false)) {
                videoSenders.forEach { it.track()?.setEnabled(false) }
                eventsFlow.tryEmit(PeerEvent.ConnectionStatus(PeerConnectionStatus.Failed, usingRelay = forceRelay))
                close()
                error("Could not enforce relay video bitrate")
            }
        }
    }

    private fun applyRelayVideoLimit(): Boolean {
        if (!limitRelayVideo) return true
        val senders = videoSenders.toList()
        val parameters = senders.map { it.parameters }
        val limit = relayVideoBitratePerEncoding(parameters.map { it.encodings.size }) ?: return true
        return senders.zip(parameters).all { (sender, params) ->
            params.encodings.forEach {
                it.minBitrateBps = null
                it.maxBitrateBps = limit
            }
            sender.setParameters(params)
        }
    }

    private fun emitConnectedStats(report: RTCStatsReport? = null) {
        if (closed.get() || raw.connectionState() != PeerConnection.PeerConnectionState.CONNECTED) return
        if (report == null) {
            raw.getStats { emitConnectedStats(it) }
            return
        }
        val stats = report.statsMap
        val pairIds = stats.values.asSequence().filter { it.type == "transport" }
            .mapNotNull { it.members["selectedCandidatePairId"] as? String }.toSet()
        selectedPairIds = pairIds
        val reportedRelay = selectedIceUsesRelay(
            stats.values.asSequence().filter { it.type == "transport" }.map { it.members },
        ) { stats[it]?.members }
        val baseline = rotationBaseline
        if (baseline != null) {
            // Old-pair polls must not acknowledge a fresh credential allocation.
            if (!relayRotationSelectedPairChanged(baseline, pairIds, reportedRelay)) return
            rotationBaseline = null
        }
        val relay = reportedRelay ?: selectedRelay
        selectedRelay = relay
        val stream = stats.values.firstOrNull {
            it.type in listOf("inbound-rtp", "outbound-rtp") &&
                (it.members["kind"] == "video" || it.members["mediaType"] == "video")
        }
        val codecId = stream?.members?.get("codecId") as? String
        val codec = stats[codecId]?.members?.get("mimeType")?.toString()?.substringAfter('/') ?: ""
        eventsFlow.tryEmit(PeerEvent.ConnectionStatus(PeerConnectionStatus.Connected, usingRelay = relay, negotiatedCodec = codec))
    }
}

private abstract class NoopAndroidPeerObserver : PeerConnection.Observer {
    override fun onSignalingChange(newState: PeerConnection.SignalingState) = Unit

    override fun onIceConnectionChange(newState: PeerConnection.IceConnectionState) = Unit

    override fun onIceConnectionReceivingChange(receiving: Boolean) = Unit

    override fun onIceGatheringChange(newState: PeerConnection.IceGatheringState) = Unit

    override fun onIceCandidatesRemoved(candidates: Array<out IceCandidate>) = Unit

    override fun onAddStream(stream: MediaStream) = Unit

    override fun onRemoveStream(stream: MediaStream) = Unit

    override fun onRenegotiationNeeded() = Unit
}

private fun sdpCreateObserver(deferred: CompletableDeferred<SessionDescription>) =
    object : SdpObserver {
        override fun onCreateSuccess(sdp: SessionDescription) {
            deferred.complete(sdp)
        }

        override fun onCreateFailure(error: String?) {
            deferred.completeExceptionally(IllegalStateException(error ?: "SDP create failed"))
        }

        override fun onSetSuccess() = Unit

        override fun onSetFailure(error: String?) = Unit
    }

private fun sdpSetObserver(deferred: CompletableDeferred<Unit>, onApplied: () -> Unit) =
    object : SdpObserver {
        override fun onCreateSuccess(sdp: SessionDescription?) = Unit

        override fun onCreateFailure(error: String?) = Unit

        override fun onSetSuccess() {
            onApplied()
            deferred.complete(Unit)
        }

        override fun onSetFailure(error: String?) {
            deferred.completeExceptionally(IllegalStateException(error ?: "SDP set failed"))
        }
    }

private fun PeerConnection.PeerConnectionState.toDomain(): PeerConnectionStatus =
    when (this) {
        PeerConnection.PeerConnectionState.NEW -> PeerConnectionStatus.New
        PeerConnection.PeerConnectionState.CONNECTING -> PeerConnectionStatus.Connecting
        PeerConnection.PeerConnectionState.CONNECTED -> PeerConnectionStatus.Connected
        PeerConnection.PeerConnectionState.DISCONNECTED -> PeerConnectionStatus.Disconnected
        PeerConnection.PeerConnectionState.FAILED -> PeerConnectionStatus.Failed
        PeerConnection.PeerConnectionState.CLOSED -> PeerConnectionStatus.Closed
    }
