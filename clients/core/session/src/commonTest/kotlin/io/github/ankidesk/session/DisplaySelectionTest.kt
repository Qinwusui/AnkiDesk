package io.github.ankidesk.session

import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.emptyFlow
import kotlinx.coroutines.test.runTest
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.CpaceExchange
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.proto.session.v1.CpaceServerHello
import io.github.ankidesk.proto.session.v1.ChannelPulse
import io.github.ankidesk.proto.session.v1.ControlMessage
import io.github.ankidesk.proto.session.v1.DisplaySlot
import io.github.ankidesk.proto.session.v1.HostCapabilities
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.RemoteVideoSink
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFails
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertSame
import kotlin.test.assertTrue

class DisplaySelectionTest {
    private class Sink(override var decodedFrames: Int = 0) : RemoteVideoSink {
        var released = 0
        override fun release() { released++ }
    }

    private class Control : AnkiDataChannel {
        override val label = "control"
        override val isOpen = true
        override val incoming = emptyFlow<ByteArray>()
        val messages = mutableListOf<ChannelPulse>()
        override fun send(data: ByteArray): Boolean {
            messages += checkNotNull(ControlMessage.ADAPTER.decode(data).pulse)
            return true
        }
        override fun close() = Unit
    }

    @Test
    fun invalidShareNeverProducesKeyConfirmation() {
        val ci = "channel".encodeToByteArray()
        val exchange = CpaceExchange.start("test-only".encodeToByteArray(), ci, "session".encodeToByteArray())
        val invalid = CpaceServerHello(share = ByteArray(32).toByteString())
        val control = Control()
        assertFalse(processServerHello(invalid, exchange, ci, control, displayPreferences(2)))
        assertTrue(control.messages.isEmpty())
    }

    @Test
    fun invalidLayoutOrWidenedGrantIsRejected() {
        val left = DisplaySlot(width = 1920, height = 1080)
        val right = DisplaySlot(left = 1920, width = 1080, height = 1920)
        val grant = HostCapabilities(screen_capture = true, displays = listOf(left, right),
            supports_channel_pulse = true, video_demand_supported = true)
        validateDisplays(grant, 2)
        validateDisplays(null, 1)
        assertFails { validateDisplays(grant, 1) }
        assertFails { validateDisplays(grant, 3) }
        assertFails { validateDisplays(grant.copy(supports_channel_pulse = false), 2) }
        assertFails { validateDisplays(grant.copy(displays = listOf(left, left)), 2) }
        assertFails { validateDisplays(grant.copy(displays = listOf(left, right.copy(left = Int.MAX_VALUE))), 2) }
        assertFails { displayPreferences(4) }
        assertTrue(displayPreferences(1).isEmpty())
        assertEquals(2, displayPreferences(2).last().toInt())
    }

    @Test
    fun sdpMustMatchTheOriginalFingerprintAndEveryApprovedSlot() {
        val fp = List(32) { "12" }.joinToString(":")
        val offer = "a=fingerprint:sha-256 $fp\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:0\r\n" +
            (1..2).joinToString("") { "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:$it\r\na=sendonly\r\na=msid:screen display-$it\r\n" }
        assertEquals(listOf("0", "1", "2"), displayMids(offer, fp, 2, true))
        assertFails { displayMids(offer, "bad", 2, true) }
        assertFails { displayMids(offer, fp, 3, true) }
        for (bad in listOf(offer + "a=fingerprint:sha-256 new\r\n", offer.replace("display-2", "display-1"),
            offer.replace("mid:2", "mid:1"), offer.replace("sendonly", "sendrecv"), offer + "m=audio 9 UDP 0\r\n")) {
            assertFails { displayMids(bad, fp, 2, true) }
        }
    }

    @Test
    fun switchWaitsForAckAndFirstNewFrame() = runTest {
        val displays = DisplaySelection(2)
        displays.bind(listOf("main", "secondary"))
        val left = Sink(1)
        val right = Sink(7)
        displays.attach("secondary", right)
        displays.attach("main", left)
        val unexpected = Sink()
        assertFails { displays.attach("extra", unexpected) }
        assertEquals(1, unexpected.released)
        assertFails { displays.enable(displays.current) }
        displays.answered()
        assertSame(left, displays.awaitFrame(displays.current))
        displays.enable(displays.current)
        val key = byteArrayOf(42)
        assertTrue(displays.wrap(key)!!.contentEquals(byteArrayOf(1, 0, 0, 0, 0, 42)))
        assertNull(displays.request(2))
        val change = checkNotNull(displays.request(1))
        assertNull(displays.request(0))
        assertNull(displays.wrap(key))
        assertFails { displays.enable(displays.current) }
        assertFails { displays.acknowledge(change) }
        val ack = change.copy(acknowledged = true)
        assertFails { displays.acknowledge(ack.copy(mask = 3)) }
        assertFails { displays.acknowledge(ack.copy(serial = 0)) }
        val selected = displays.acknowledge(ack)
        assertFails { displays.acknowledge(ack) }
        val pending = async { displays.awaitFrame(selected) }
        delay(100)
        assertFalse(pending.isCompleted)
        assertNull(displays.wrap(key))
        right.decodedFrames++
        assertSame(right, pending.await())
        displays.enable(selected)
        assertTrue(displays.wrap(key)!!.contentEquals(byteArrayOf(2, 0, 0, 0, 1, 42)))
        val epoch = ByteArray(16) { 2 }.toByteString()
        val ctrl = Control()
        displays.receivePulse(ChannelPulse(nonce = epoch, input_epoch = epoch), ctrl)
        assertTrue(ctrl.messages.single().reply)
        assertTrue(displays.wrap(key)!!.contentEquals(byteArrayOf(0) + epoch.toByteArray() + byteArrayOf(2, 0, 0, 0, 1, 42)))
        displays.close()
        displays.close()
        assertNull(displays.wrap(key))
        assertTrue(left.released == 1 && right.released == 1)
    }

    @Test
    fun missingOfferAndFrozenDisplayFailRatherThanCancellingOnlyTheTimer() = runTest {
        val display = DisplaySelection(2)
        assertEquals("Display negotiation timed out", assertFails { display.heartbeat(Control()) }.message)
        display.bind(listOf("m1", "m2"))
        display.attach("m1", Sink())
        display.attach("m2", Sink())
        display.answered()
        assertEquals("No new frame on selected display", assertFails { display.awaitFrame(display.current) }.message)
        assertNull(display.wrap(byteArrayOf(1)))
        display.close()
    }

    @Test
    fun noHeartbeatBeforeAnswerAndNoUnlimitedPendingSubscription() = runTest {
        val displays = DisplaySelection(2)
        val ctrl = Control()
        val heartbeat = async { runCatching { displays.heartbeat(ctrl) } }
        delay(500)
        assertTrue(ctrl.messages.isEmpty())
        displays.answered()
        repeat(16) {
            delay(1_000)
            val sent = ctrl.messages.last()
            assertTrue(sent.nonce.size == 16 && !sent.reply)
            displays.receivePulse(sent.copy(reply = true), ctrl)
        }
        assertTrue(heartbeat.await().exceptionOrNull()?.message == "Display selection timed out")
        displays.close()
    }

    @Test
    fun videoProfilePresetsAndAutoDisplayAnswerEncodeAndValidate() {
        val smart = videoProfilePreferences(VideoQualityPreset.Smart, count = 1, autoDisplays = true)
        val smooth = videoProfilePreferences(VideoQualityPreset.Smooth, count = 1, autoDisplays = false)
        val detail = videoProfilePreferences(VideoQualityPreset.Detail, count = 1, autoDisplays = true)
        assertTrue(smart.isNotEmpty() && smooth.isNotEmpty() && detail.isNotEmpty())
        assertEquals(listOf(0x48.toByte(), 1.toByte()), smart.takeLast(2))
        assertFalse(smooth.takeLast(2) == listOf(0x48.toByte(), 1.toByte()))
        assertTrue(detail.takeLast(2) == listOf(0x48.toByte(), 1.toByte()))

        assertNull(parseAutoDisplayAnswer(byteArrayOf()))
        val label = "AnkiDesk/display-rate/1".encodeToByteArray()
        val answer2 = byteArrayOf(0x0a, label.size.toByte()) + label + byteArrayOf(0x10, 2, 0x18, 1)
        assertEquals(2, parseAutoDisplayAnswer(answer2))
        val answer3 = byteArrayOf(0x0a, label.size.toByte()) + label + byteArrayOf(0x10, 3)
        assertEquals(3, parseAutoDisplayAnswer(answer3))
        assertFails { parseAutoDisplayAnswer(byteArrayOf(0x0a, label.size.toByte()) + label + byteArrayOf(0x10, 4)) }
        assertFails { parseAutoDisplayAnswer(byteArrayOf(0x0a, 3, 'b'.code.toByte(), 'a'.code.toByte(), 'd'.code.toByte(), 0x10, 2)) }
        assertFails { parseAutoDisplayAnswer(answer2 + byteArrayOf(0x20, 1)) }
    }

    @Test
    fun singleDisplayPulseAndInputEpochWrapping() {
        val attempt = ControllerAttempt("session-1", displayCount = 1)
        assertNull(attempt.displays)
        val payload = byteArrayOf(7, 8, 9)
        assertTrue(attempt.wrapSingleDisplayInput(payload).contentEquals(payload))

        val control = Control()
        val nonce = ByteArray(16) { (it + 1).toByte() }.toByteString()
        val epoch = ByteArray(16) { (it + 32).toByte() }.toByteString()
        replySingleDisplayPulse(ChannelPulse(nonce = nonce), control) { pulse ->
            if (pulse.input_epoch.size == 16) attempt.singleDisplayInputEpoch.value = pulse.input_epoch
        }
        assertEquals(1, control.messages.size)
        assertEquals(ChannelPulse(nonce = nonce, reply = true), control.messages.last())
        assertTrue(attempt.wrapSingleDisplayInput(payload).contentEquals(payload))

        replySingleDisplayPulse(ChannelPulse(nonce = nonce, input_epoch = epoch), control) { pulse ->
            if (pulse.input_epoch.size == 16) attempt.singleDisplayInputEpoch.value = pulse.input_epoch
        }
        assertEquals(2, control.messages.size)
        assertEquals(ChannelPulse(nonce = nonce, reply = true), control.messages.last())
        assertTrue(attempt.wrapSingleDisplayInput(payload).contentEquals(byteArrayOf(0) + epoch.toByteArray() + payload))

        assertFails { replySingleDisplayPulse(ChannelPulse(nonce = nonce, reply = true), control) {} }
        assertFails { replySingleDisplayPulse(ChannelPulse(nonce = ByteArray(8).toByteString()), control) {} }
        assertFails { replySingleDisplayPulse(ChannelPulse(nonce = nonce, input_epoch = ByteArray(8).toByteString()), control) {} }
        attempt.close()
    }
}
