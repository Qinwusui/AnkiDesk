@file:OptIn(kotlinx.cinterop.ExperimentalForeignApi::class, kotlinx.cinterop.BetaInteropApi::class)

package io.github.ankidesk.ui.app

import kotlinx.cinterop.addressOf
import kotlinx.cinterop.usePinned
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.receiveAsFlow
import platform.Foundation.NSData
import platform.Foundation.NSURLSessionConfiguration
import platform.Foundation.create
import platform.UIKit.UIView
import platform.posix.memcpy
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.webrtc.*

// Keep the SDK in the Swift target. Kotlin owns the authenticated session and byte streams.
class IosIce(val urls: List<String>, val user: String, val credential: String)

interface IosMedia {
    fun freeBytes(): Long
    fun metered(): Boolean
    fun pick(folder: Boolean, namespace: String, result: (List<String>) -> Unit)
    fun share(namespace: String, ref: String, copy: Boolean): Boolean
    fun paste(namespace: String, result: (List<String>) -> Unit): Boolean
    fun connect(
        ice: List<IosIce>,
        relay: Boolean,
        proxyMode: String,
        proxyHost: String,
        proxyPort: Int,
        proxyUser: String,
        proxyPass: String,
        events: IosPeerEvents,
    ): IosPeer?
    fun readSecret(key: String): String?
    fun saveSecret(key: String, value: String?)
    fun configureSession(
        config: NSURLSessionConfiguration,
        mode: String,
        host: String,
        port: Int,
        username: String,
        password: String,
    )
    fun probeTurnTls(
        host: String,
        port: Int,
        mode: String,
        proxyHost: String,
        proxyPort: Int,
        username: String,
        password: String,
        timeoutMs: Int,
        completion: (Boolean, Long, String?) -> Unit,
    )
}

interface IosPeer {
    fun channel(name: String, ordered: Boolean, retries: Int): IosPipe?
    fun describe(offer: Boolean, result: (String?) -> Unit)
    fun applySdp(local: Boolean, offer: Boolean, sdp: String, result: (Boolean) -> Unit)
    fun candidate(sdp: String, mid: String, index: Int)
    fun updateRelayServers(ice: List<IosIce>): Boolean
    fun latency(result: (Int) -> Unit)
    fun close()
}

interface IosPipe {
    val label: String
    val buffered: Long
    val opened: Boolean
    fun observe(events: IosPipeEvents)
    fun send(packet: NSData): Boolean
    fun close()
}

interface IosPipeEvents {
    fun ready()
    fun stopped()
    fun receive(packet: NSData)
}

interface IosVideo {
    val frames: Int
    fun view(resize: (Int, Int) -> Unit): UIView
    fun detach(view: UIView)
    fun releaseTrack()
}

interface IosPeerEvents {
    fun ice(sdp: String, mid: String, index: Int)
    fun state(name: String, relay: Boolean, codec: String)
    fun video(track: IosVideo, mid: String)
    fun incoming(pipe: IosPipe)
}

internal fun ByteArray.data(): NSData = if (isEmpty()) NSData() else usePinned { NSData.create(bytes = it.addressOf(0), length = size.toULong()) }
internal fun NSData.array(): ByteArray = ByteArray(length.toInt()).also { dst ->
    if (dst.isNotEmpty()) dst.usePinned { memcpy(it.addressOf(0), bytes, length) }
}

internal class AppleRtc(
    private val media: IosMedia,
    private val proxyProvider: () -> EffectiveProxy = { EffectiveProxy() },
) : WebRtcEngine {
    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection {
        val proxy = proxyProvider()
        val effectiveRelay = forceRelay || proxy.isManualActive
        return ApplePeer(media, iceServers.map { IosIce(it.urls, it.username, it.credential) }, effectiveRelay, proxy)
    }
}

private class ApplePeer(media: IosMedia, ice: List<IosIce>, relay: Boolean, proxy: EffectiveProxy) : AnkiPeerConnection, IosPeerEvents {
    private val queue = Channel<PeerEvent>(256)
    override val events = queue.receiveAsFlow()
    private val peer =
        checkNotNull(
            media.connect(
                ice = ice,
                relay = relay,
                proxyMode = proxy.mode.wire,
                proxyHost = proxy.host,
                proxyPort = proxy.port,
                proxyUser = proxy.username,
                proxyPass = proxy.password,
                events = this,
            ),
        )
    @kotlin.concurrent.Volatile override var localFingerprint: String? = null
        private set
    @kotlin.concurrent.Volatile override var remoteFingerprint: String? = null
        private set

    private fun emit(event: PeerEvent) {
        if (!queue.trySend(event).isSuccess) queue.close(IllegalStateException("RTC event overflow"))
    }

    override fun ice(sdp: String, mid: String, index: Int) = emit(PeerEvent.IceCandidateDiscovered(sdp, mid, index))
    override fun state(name: String, relay: Boolean, codec: String) = emit(PeerEvent.ConnectionStatus(PeerConnectionStatus.valueOf(name), relay, codec))
    override fun video(track: IosVideo, mid: String) = emit(PeerEvent.RemoteVideoTrack(AppleSink(track), mid))
    override fun incoming(pipe: IosPipe) { Pipe(pipe) }

    private inner class Pipe(private val raw: IosPipe) : AnkiDataChannel, IosPipeEvents {
        override val label = raw.label
        private val packets = Channel<ByteArray>(if (label == "pointer") Channel.CONFLATED else 128)
        override val incoming = packets.receiveAsFlow()
        override val bufferedBytes get() = raw.buffered
        override val isOpen get() = raw.opened
        init { raw.observe(this) }
        override fun ready() = emit(PeerEvent.DataChannelOpened(this))
        override fun stopped() { if (packets.close()) emit(PeerEvent.DataChannelStopped(label)) }
        override fun receive(packet: NSData) {
            val max = if (label == "file-stream" || label == "exchange-v1") 16400uL else 262144uL
            if (packet.length > max || packets.trySend(packet.array()).isFailure) stopped()
        }
        override fun send(data: ByteArray) = raw.send(data.data())
        override fun close() { raw.close(); stopped() }
    }

    override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel =
        Pipe(checkNotNull(peer.channel(label, ordered, maxRetransmits ?: -1)))
    private suspend fun describe(offer: Boolean): String {
        val result = CompletableDeferred<String?>()
        peer.describe(offer) { result.complete(it) }
        return checkNotNull(result.await()) { "RTC description failed" }
    }
    override suspend fun createOffer() = describe(true)
    override suspend fun createAnswer() = describe(false)
    private suspend fun apply(local: Boolean, type: SignalingSdpType, sdp: String) {
        val result = CompletableDeferred<Boolean>()
        peer.applySdp(local, type == SignalingSdpType.Offer, sdp) { result.complete(it) }
        check(result.await()) { "RTC rejected description" }
        val fingerprint = extractSha256Fingerprint(sdp)
        if (local) localFingerprint = fingerprint else remoteFingerprint = fingerprint
    }
    override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) = apply(true, type, sdp)
    override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) = apply(false, type, sdp)
    override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) = peer.candidate(candidate, sdpMid, sdpMLineIndex)
    override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle? = null
    override suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean =
        peer.updateRelayServers(servers.map { IosIce(it.urls, it.username, it.credential) })

    override suspend fun roundTripTimeMillis(): Int? {
        val result = CompletableDeferred<Int>()
        peer.latency { result.complete(it) }
        return result.await().takeIf { it >= 0 }
    }
    override fun close() { queue.close(); peer.close() }
}

private class AppleSink(private val track: IosVideo) : IosVideoSink {
    override val decodedFrames get() = track.frames
    override fun makeView(onSize: (Int, Int) -> Unit) = track.view(onSize)
    override fun detach(view: UIView) = track.detach(view)
    override fun release() = track.releaseTrack()
}
