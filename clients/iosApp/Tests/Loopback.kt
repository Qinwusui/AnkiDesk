package io.github.ankidesk.ui.app

import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.first
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.webrtc.*

// Included only by the standalone simulator harness, never by the app or an archive.
fun runLoopback(media: IosMedia, video: () -> Unit, finished: (String) -> Unit) {
    CoroutineScope(Dispatchers.Default).launch {
        val result = runCatching { withTimeout(20_000) { loop(media, video) } }
        finished(result.exceptionOrNull()?.stackTraceToString() ?: "PASS")
    }
}

private suspend fun loop(media: IosMedia, video: () -> Unit) = coroutineScope {
    val rtc = AppleRtc(media)
    val a = rtc.createPeerConnection(emptyList(), false)
    val b = rtc.createPeerConnection(emptyList(), false)
    val decoded = CompletableDeferred<RemoteVideoSink>()
    val received = Channel<AnkiDataChannel>(8)
    val opened = Channel<AnkiDataChannel>(8)
    fun observe(peer: AnkiPeerConnection, target: AnkiPeerConnection, pipe: Channel<AnkiDataChannel>) = launch {
        peer.events.collect {
            when (it) {
                is PeerEvent.IceCandidateDiscovered -> target.addIceCandidate(it.candidate, it.sdpMid, it.sdpMLineIndex)
                is PeerEvent.DataChannelOpened -> pipe.send(it.channel)
                is PeerEvent.RemoteVideoTrack -> { check(!it.mid.isNullOrEmpty()); decoded.complete(it.sink) }
                else -> Unit
            }
        }
    }
    val jobs = listOf(observe(a, b, opened), observe(b, a, received))
    try {
        val labels = listOf("control", "input", "pointer", "exchange-v1", "file-stream")
        for (label in labels.take(3)) a.createDataChannel(label, label != "pointer", if (label == "pointer") 0 else null)
        val offer = a.createOffer()
        b.setRemoteDescription(SignalingSdpType.Offer, offer)
        a.setLocalDescription(SignalingSdpType.Offer, offer)
        val answer = b.createAnswer()
        a.setRemoteDescription(SignalingSdpType.Answer, answer)
        b.setLocalDescription(SignalingSdpType.Answer, answer)
        check(a.localFingerprint != null && a.localFingerprint == b.remoteFingerprint && a.remoteFingerprint == b.localFingerprint)
        for (count in listOf(3, 2)) {
            if (count == 2) labels.takeLast(2).forEach { a.createDataChannel(it, true) }
            val local = List(count) { opened.receive() }.associateBy { it.label }
            repeat(count) {
                val remote = received.receive()
                val channel = local.getValue(remote.label)
                val data = ByteArray(if (channel.label == "file-stream") 16384 else 64) { it.toByte() }
                check(channel.send(data))
                check(remote.incoming.first().contentEquals(data))
                check(remote.send(data))
                check(channel.incoming.first().contentEquals(data))
            }
        }
        video()
        val mediaOffer = b.createOffer()
        b.setLocalDescription(SignalingSdpType.Offer, mediaOffer)
        a.setRemoteDescription(SignalingSdpType.Offer, mediaOffer)
        val mediaAnswer = a.createAnswer()
        a.setLocalDescription(SignalingSdpType.Answer, mediaAnswer)
        b.setRemoteDescription(SignalingSdpType.Answer, mediaAnswer)
        val sink = decoded.await()
        while (sink.decodedFrames < 3) delay(20)
        sink.release()
    } finally {
        jobs.forEach { it.cancel() }
        a.close(); b.close()
    }
}
