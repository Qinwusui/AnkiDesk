package io.github.ankidesk.session

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.withTimeoutOrNull
import okio.ByteString
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.secureRandomBytes
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.proto.session.v1.ChannelPulse
import io.github.ankidesk.proto.session.v1.ControlMessage
import io.github.ankidesk.proto.session.v1.DisplaySubscription
import io.github.ankidesk.proto.session.v1.HostCapabilities
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.RemoteVideoSink

private fun encodeVarint(value: Int): ByteArray {
    var v = value
    val out = ArrayList<Byte>(5)
    while ((v and 0x7f.inv()) != 0) {
        out.add(((v and 0x7f) or 0x80).toByte())
        v = v ushr 7
    }
    out.add((v and 0x7f).toByte())
    return out.toByteArray()
}

private fun encodeVarintField(tag: Int, value: Int): ByteArray =
    encodeVarint(tag shl 3) + encodeVarint(value)

private fun encodeBytesField(tag: Int, bytes: ByteArray): ByteArray =
    encodeVarint((tag shl 3) or 2) + encodeVarint(bytes.size) + bytes

/** Wire-compatible with native `VideoProfile`, bound into the CPace transcript. */
internal fun videoProfilePreferences(
    preset: VideoQualityPreset = VideoQualityPreset.Smart,
    count: Int = 1,
    autoDisplays: Boolean = false,
): ByteArray {
    require(count in 1..3)
    val label = "AnkiDesk/video-limits/1".encodeToByteArray()
    if (count > 1) {
        return encodeBytesField(1, label) +
            encodeVarintField(2, 1080) +
            encodeVarintField(3, 30) +
            encodeVarintField(5, count)
    }
    var out =
        encodeBytesField(1, label) +
            encodeVarintField(2, preset.height) +
            encodeVarintField(3, preset.fps)
    if (preset.wireMode != 0) out += encodeVarintField(4, preset.wireMode)
    if (autoDisplays) out += encodeVarintField(9, 1)
    return out
}

/** Parses `AnkiDesk/display-rate/1` answer inside `CpaceServerHello.associated_data`. */
internal fun parseAutoDisplayAnswer(bytes: ByteArray): Int? {
    if (bytes.isEmpty()) return null
    require(bytes.size <= 64)
    var pos = 0

    fun readVarint(): Int {
        var result = 0
        var shift = 0
        while (pos < bytes.size && shift < 32) {
            val b = bytes[pos++].toInt() and 0xff
            result = result or ((b and 0x7f) shl shift)
            if ((b and 0x80) == 0) return result
            shift += 7
        }
        error("Truncated varint")
    }

    var label: String? = null
    var count: Int? = null
    var policy: Int? = null
    while (pos < bytes.size) {
        val header = readVarint()
        val tag = header ushr 3
        val wireType = header and 7
        when (tag) {
            1 -> {
                require(wireType == 2 && label == null)
                val len = readVarint()
                require(len >= 0 && pos + len <= bytes.size)
                label = bytes.decodeToString(pos, pos + len)
                pos += len
            }

            2 -> {
                require(wireType == 0 && count == null)
                count = readVarint()
            }

            3 -> {
                require(wireType == 0 && policy == null)
                policy = readVarint()
            }

            else -> {
                error("Unexpected field tag $tag")
            }
        }
    }
    require(label == "AnkiDesk/display-rate/1")
    val resolved = requireNotNull(count)
    require(resolved in 2..3 && (policy == null || policy in 1..4))
    return resolved
}

/** Wire-compatible with the native VideoProfile, bound into the CPace transcript. */
internal fun displayPreferences(count: Int): ByteArray {
    require(count in 1..3)
    if (count == 1) return byteArrayOf()
    return videoProfilePreferences(count = count)
}

internal fun validateDisplays(caps: HostCapabilities?, count: Int) {
    if (count == 1) {
        require(caps?.displays.isNullOrEmpty())
        return
    }
    requireNotNull(caps)
    require(count in 2..3 && caps.screen_capture && caps.supports_channel_pulse && caps.video_demand_supported)
    val screens = caps.displays
    require(screens.size == count && screens.any { it.left == 0 } && screens.any { it.top == 0 })
    screens.forEachIndexed { index, screen ->
        require(screen.width in 16..16384 && screen.height in 16..16384)
        require(screen.left in 0..65536 - screen.width && screen.top in 0..65536 - screen.height)
        screens.take(index).forEach { other ->
            require(screen.left + screen.width <= other.left || other.left + other.width <= screen.left ||
                screen.top + screen.height <= other.top || other.top + other.height <= screen.top)
        }
    }
}

/** Match by negotiated MID, never callback order or an SDK-generated track id. */
internal fun displayMids(sdp: String, expectedFingerprint: String, count: Int, offer: Boolean): List<String> {
    require(count in 2..3 && sdp.length in 1..16384 && '\u0000' !in sdp)
    val lines = sdp.lineSequence().map { it.trim() }.toList()
    val fingerprints = lines.filter { it.startsWith("a=fingerprint:", ignoreCase = true) }
    require(expectedFingerprint.matches(Regex("[a-fA-F0-9]{2}(:[a-fA-F0-9]{2}){31}")) && fingerprints.isNotEmpty() &&
        fingerprints.all { it.equals("a=fingerprint:sha-256 $expectedFingerprint", ignoreCase = true) })
    val sections = lines.indices.filter { lines[it].startsWith("m=") }
    require(sections.size == count + 1 && lines[sections.first()].matches(
        Regex("m=application [1-9][0-9]{0,4} UDP/DTLS/SCTP webrtc-datachannel"),
    ))
    val mids = sections.mapIndexed { index, start ->
        val section = lines.subList(start, sections.getOrNull(index + 1) ?: lines.size)
        val mid = section.single { it.startsWith("a=mid:") }.substringAfter(':')
        require(mid.matches(Regex("[A-Za-z0-9_-]{1,32}")))
        if (index > 0) {
            require(section.first().matches(Regex("m=video [1-9][0-9]{0,4} UDP/TLS/RTP/SAVPF [0-9]+( [0-9]+)*")))
            require(section.single { it in directions } == if (offer) "a=sendonly" else "a=recvonly")
            if (offer) require(section.single { it.startsWith("a=msid:") } == "a=msid:screen display-$index")
        }
        mid
    }
    require(mids.distinct().size == mids.size)
    return mids
}

private val directions = setOf("a=sendonly", "a=recvonly", "a=sendrecv", "a=inactive")

/** One non-reusable revision at a time; equality of dimensions is not proof of a new frame. */
internal class DisplaySelection(val count: Int, val options: ByteArray = displayPreferences(count)) {
    data class Route(val serial: Int, val index: Int, val ready: Boolean)
    private val negotiated = CompletableDeferred<Unit>()
    private val route = MutableStateFlow(Route(0, 0, false))
    private val epoch = MutableStateFlow(ByteString.EMPTY)
    private val outstanding = MutableStateFlow(ByteString.EMPTY)
    private val sinks = MutableStateFlow<Map<String, RemoteVideoSink>>(emptyMap())
    private val mids = MutableStateFlow<List<String>>(emptyList())
    private val closed = MutableStateFlow(false)
    private val lastAck = MutableStateFlow(0)
    val current get() = route.value

    fun bind(ids: List<String>) {
        require(ids.size == count && ids.distinct().size == count && !closed.value && mids.compareAndSet(emptyList(), ids))
    }

    fun attach(mid: String?, sink: RemoteVideoSink) {
        val old = sinks.value
        if (closed.value || mid == null || mid !in mids.value || mid in old || !sinks.compareAndSet(old, old + (mid to sink))) {
            sink.release()
            error("Unexpected display track")
        }
    }

    fun request(index: Int): DisplaySubscription? {
        val previous = route.value
        if (closed.value || !previous.ready || index !in 0 until count || index == previous.index || previous.serial == Int.MAX_VALUE) return null
        val next = Route(previous.serial + 1, index, false)
        if (!route.compareAndSet(previous, next)) return null
        return DisplaySubscription(serial = next.serial, mask = 1 shl index)
    }

    fun acknowledge(ack: DisplaySubscription): Route {
        val next = route.value
        require(!closed.value && !next.ready && next.serial > 0)
        require(ack.acknowledged && ack.serial == next.serial && ack.mask == (1 shl next.index) && ack.unknownFields.size == 0)
        require(lastAck.compareAndSet(next.serial - 1, next.serial))
        return next
    }

    suspend fun awaitFrame(next: Route): RemoteVideoSink = withTimeoutOrNull(15_000L) {
        negotiated.await()
        check(next.serial == lastAck.value && !next.ready)
        while (!closed.value && sinks.value.size != count) delay(20)
        check(!closed.value)
        val selected = sinks.value.getValue(mids.value[next.index])
        val before = if (next.serial == 0) 0 else selected.decodedFrames
        while (!closed.value && selected.decodedFrames <= before) delay(20)
        check(!closed.value && next == route.value)
        selected
    } ?: error("No new frame on selected display")

    fun enable(next: Route) {
        check(negotiated.isCompleted && !closed.value && !next.ready && lastAck.value == next.serial &&
            route.compareAndSet(next, next.copy(ready = true)))
    }

    fun wrap(bytes: ByteArray): ByteArray? {
        val selected = current
        if (closed.value || !selected.ready) return null
        val serial = selected.serial
        val tag = byteArrayOf((selected.index + 1).toByte(), (serial ushr 24).toByte(), (serial ushr 16).toByte(),
            (serial ushr 8).toByte(), serial.toByte())
        val token = epoch.value
        val packet = if (token.size == 0) tag + bytes else byteArrayOf(0) + token.toByteArray() + tag + bytes
        return packet.takeIf { route.value == selected && !closed.value }
    }

    fun receivePulse(pulse: ChannelPulse, control: AnkiDataChannel) {
        require(pulse.nonce.size == 16 && !closed.value)
        if (pulse.reply) {
            require(pulse.input_epoch.size == 0)
            outstanding.compareAndSet(pulse.nonce, ByteString.EMPTY)
            return
        }
        if (pulse.input_epoch.size != 0) {
            require(pulse.input_epoch.size == 16)
            epoch.value = pulse.input_epoch
        }
        val reply = ChannelPulse(nonce = pulse.nonce, reply = true)
        check(control.send(ControlMessage.ADAPTER.encode(ControlMessage(pulse = reply))))
    }

    // The Host is still reading its SDP answer at this point. An earlier
    // heartbeat would be parsed as an unexpected negotiation message.
    fun answered() {
        check(negotiated.complete(Unit))
    }

    suspend fun heartbeat(control: AnkiDataChannel) {
        check(withTimeoutOrNull(12_000L) { negotiated.await() } != null) { "Display negotiation timed out" }
        var missed = 0
        var waitTicks = 0
        var serial = 0
        while (!closed.value) {
            val current = route.value
            if (current.serial != serial || current.ready) waitTicks = 0
            serial = current.serial
            check(current.ready || ++waitTicks <= 16) { "Display selection timed out" }
            // Keep a single read of the outstanding value. A concurrent ACK
            // must never turn a retry into an empty-nonce challenge.
            var nonce = outstanding.value
            if (nonce == ByteString.EMPTY) {
                nonce = secureRandomBytes(16).toByteString()
                outstanding.value = nonce
                missed = 0
            }
            check(++missed <= 3) { "Display heartbeat timed out" }
            val request = ChannelPulse(nonce = nonce)
            check(control.send(ControlMessage.ADAPTER.encode(ControlMessage(pulse = request))))
            delay(1_000L)
        }
    }

    fun close() {
        if (closed.compareAndSet(false, true)) {
            negotiated.cancel()
            sinks.value.values.forEach { runCatching { it.release() } }
            sinks.value = emptyMap()
        }
    }
}
