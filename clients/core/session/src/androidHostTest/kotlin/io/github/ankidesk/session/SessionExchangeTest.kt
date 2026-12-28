package io.github.ankidesk.session

import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.webrtc.AnkiDataChannel
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

class SessionExchangeTest {
    @Test
    fun relayBlocksOutgoingAndIncomingPngWhileTextStillWorks() = runTest {
        val pair = exchangePair()
        backgroundScope.launch { serveSessionExchange(pair.wireA, pair.a, initialAutoSync = true, pngAllowed = { false }) }
        backgroundScope.launch { serveSessionExchange(pair.wireB, pair.b, initialAutoSync = true) }
        val relay = requireNotNull(pair.a.first { it != null })
        val legacy = requireNotNull(pair.b.first { it != null })
        val png = ExchangeContent(ExchangeKind.Png, byteArrayOf(1, 2, 3))
        assertEquals(ExchangeResult.Declined, relay.send(png))
        assertEquals(ExchangeResult.Declined, legacy.send(png))
        assertNull(relay.received.value)
        assertNull(legacy.received.value)
        assertEquals(ExchangeResult.Delivered, legacy.send(ExchangeContent(ExchangeKind.Text, "text".encodeToByteArray())))
        assertEquals(ExchangeKind.Text, relay.received.value?.offer?.kind)
    }

    @Test
    fun pendingPngCannotBeAcceptedAfterPathBecomesRelay() = runTest {
        val pair = exchangePair()
        var direct = true
        backgroundScope.launch { serveSessionExchange(pair.wireA, pair.a) }
        backgroundScope.launch { serveSessionExchange(pair.wireB, pair.b, pngAllowed = { direct }) }
        val sender = requireNotNull(pair.a.first { it != null })
        val receiver = requireNotNull(pair.b.first { it != null })
        val outgoing = async { sender.send(ExchangeContent(ExchangeKind.Png, byteArrayOf(1))) }
        val offer = requireNotNull(receiver.pending.first { it != null })
        direct = false
        assertTrue(receiver.respond(offer, true))
        assertEquals(ExchangeResult.Declined, outgoing.await())
        assertNull(receiver.received.value)
    }

    @Test
    fun waitsForConsentAndDeliversBidirectionalMultichunkData() =
        runTest {
            val pair = exchangePair()
            backgroundScope.launch { serveSessionExchange(pair.wireA, pair.a) }
            backgroundScope.launch { serveSessionExchange(pair.wireB, pair.b) }
            val sender = requireNotNull(pair.a.first { it != null })
            val receiver = requireNotNull(pair.b.first { it != null })
            val file = ByteArray(61_973) { (it % 251).toByte() }
            val text = "AnkiDesk 中文 😀".encodeToByteArray()
            val outbound = async { sender.send(ExchangeContent(ExchangeKind.Png, file)) }
            val reverse = async { receiver.send(ExchangeContent(ExchangeKind.Text, text)) }
            val offer = requireNotNull(receiver.pending.first { it != null })
            val reverseOffer = requireNotNull(sender.pending.first { it != null })
            assertFalse(outbound.isCompleted)
            assertNull(receiver.received.value)
            assertEquals(ExchangeKind.Png, offer.kind)
            assertTrue(receiver.respond(offer, true))
            assertTrue(sender.respond(reverseOffer, true))
            assertEquals(ExchangeResult.Delivered, outbound.await())
            assertEquals(ExchangeResult.Delivered, reverse.await())
            val delivered = requireNotNull(receiver.received.value)
            assertContentEquals(file, delivered.bytes)
            assertContentEquals(text, sender.received.value?.bytes)
            assertTrue(receiver.consume(delivered))
            assertFalse(receiver.consume(delivered))
        }

    @Test
    fun emptyContentAndDeclinedOffersNeverTransferContent() =
        runTest {
            val pair = exchangePair()
            backgroundScope.launch { serveSessionExchange(pair.wireA, pair.a) }
            backgroundScope.launch { serveSessionExchange(pair.wireB, pair.b) }
            val sender = requireNotNull(pair.a.first { it != null })
            val receiver = requireNotNull(pair.b.first { it != null })
            assertEquals(ExchangeResult.Failed, sender.send(ExchangeContent(ExchangeKind.Png, byteArrayOf())))
            assertEquals(ExchangeResult.Failed, sender.send(ExchangeContent(ExchangeKind.Text, ByteArray(ExchangeKind.Text.maxBytes + 1))))
            val outgoing = async { sender.send(ExchangeContent(ExchangeKind.Text, byteArrayOf(1))) }
            val offer = requireNotNull(receiver.pending.first { it != null })
            assertFalse(receiver.respond(offer.copy(), true))
            assertTrue(receiver.respond(offer, false))
            assertEquals(ExchangeResult.Declined, outgoing.await())
            assertNull(receiver.received.value)
        }

    @Test
    fun autoSyncAcceptsWithoutPromptAndSuppressesEchoes() =
        runTest {
            val pair = exchangePair()
            backgroundScope.launch { serveSessionExchange(pair.wireA, pair.a, initialAutoSync = true) }
            backgroundScope.launch { serveSessionExchange(pair.wireB, pair.b, initialAutoSync = true) }
            val sender = requireNotNull(pair.a.first { it != null })
            val receiver = requireNotNull(pair.b.first { it != null })
            val payload = "auto clipboard sync 中文".encodeToByteArray()
            assertTrue(receiver.autoSync.value)
            assertEquals(ExchangeResult.Delivered, sender.send(ExchangeContent(ExchangeKind.Text, payload)))
            assertNull(receiver.pending.value)
            val delivered = requireNotNull(receiver.received.first { it != null })
            assertContentEquals(payload, delivered.bytes)
            receiver.recordLocalWrite(delivered.bytes)
            assertTrue(receiver.shouldSuppressEcho(payload))
            assertFalse(receiver.shouldSuppressEcho("different".encodeToByteArray()))
            receiver.setAutoSync(false)
            assertFalse(receiver.autoSync.value)
        }
}

private class PairWire(private val input: Channel<ByteArray>, private val output: Channel<ByteArray>) : AnkiDataChannel {
    override val label = SESSION_EXCHANGE_CHANNEL
    override val incoming = input.receiveAsFlow()
    override var isOpen = true
        private set

    override fun send(data: ByteArray): Boolean = isOpen && output.trySend(data.copyOf()).isSuccess

    override fun close() {
        isOpen = false
        input.close()
        output.close()
    }
}

private class ExchangePair(val wireA: PairWire, val wireB: PairWire) {
    val a = MutableStateFlow<SessionExchange?>(null)
    val b = MutableStateFlow<SessionExchange?>(null)
}

private fun exchangePair(): ExchangePair {
    val a = Channel<ByteArray>(Channel.BUFFERED)
    val b = Channel<ByteArray>(Channel.BUFFERED)
    return ExchangePair(PairWire(a, b), PairWire(b, a))
}
