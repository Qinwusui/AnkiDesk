package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeoutOrNull
import okio.Buffer
import okio.ByteString
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.webrtc.AnkiDataChannel
import kotlin.time.ComparableTimeMark
import kotlin.time.Duration.Companion.milliseconds
import kotlin.time.TimeSource

internal const val SESSION_EXCHANGE_CHANNEL = "exchange-v1"
private const val HELLO = 1
private const val OFFER = 2
private const val ACCEPT = 3
private const val DECLINE = 4
private const val DATA = 5
private const val ACK = 6
private const val ABORT = 7
private const val CHUNK = 16 * 1024
private const val IO_TIMEOUT_MS = 15_000L
private const val OFFER_TIMEOUT_MS = 90_000L

/** Limits are validated before allocating or accepting any content. */
enum class ExchangeKind(val wireId: Int, val maxBytes: Int) {
    Text(0, 64 * 1024),
    Png(1, 4 * 1024 * 1024),
}

data class ExchangeOffer(val id: Int, val kind: ExchangeKind, val bytes: Int)

class ExchangeContent(val kind: ExchangeKind, val bytes: ByteArray)

class ReceivedExchange(val offer: ExchangeOffer, val bytes: ByteArray)

enum class ExchangeResult { Delivered, Declined, Failed, Busy }

private class Incoming(val offer: ExchangeOffer, val hash: ByteString, var data: Buffer? = null)

/** Only attached after CPace succeeds. Never reads or writes a system clipboard or file path. */
class SessionExchange internal constructor(
    private val wire: AnkiDataChannel,
    initialAutoSync: Boolean = false,
    private val pngAllowed: () -> Boolean = { true },
) {
    private val lock = Mutex()
    private val sending = Mutex()
    private val replies = Channel<Pair<Int, Int>>(2)
    private val peer = MutableStateFlow<Boolean?>(null)
    private val offerState = MutableStateFlow<ExchangeOffer?>(null)
    private val receivedState = MutableStateFlow<ReceivedExchange?>(null)
    private val sendingState = MutableStateFlow(false)
    private val autoSyncState = MutableStateFlow(initialAutoSync)
    private var incoming: Incoming? = null
    private var counter = 0
    private var lastWrittenDigest: ByteString? = null
    private var suppressUntil: ComparableTimeMark? = null

    val pending: StateFlow<ExchangeOffer?> = offerState.asStateFlow()
    val received: StateFlow<ReceivedExchange?> = receivedState.asStateFlow()
    val busy: StateFlow<Boolean> = sendingState.asStateFlow()
    val autoSync: StateFlow<Boolean> = autoSyncState.asStateFlow()

    fun setAutoSync(enabled: Boolean) {
        autoSyncState.value = enabled
    }

    fun recordLocalWrite(bytes: ByteArray) {
        lastWrittenDigest = bytes.toByteString().sha256()
        suppressUntil = TimeSource.Monotonic.markNow() + ECHO_SUPPRESS_WINDOW_MS.milliseconds
    }

    fun shouldSuppressEcho(bytes: ByteArray): Boolean {
        val until = suppressUntil ?: return false
        return !until.hasPassedNow() && lastWrittenDigest == bytes.toByteString().sha256()
    }

    internal fun start(): Boolean = packet(HELLO) { writeByte(0) }

    internal suspend fun awaitPeer(): Boolean =
        withTimeoutOrNull(IO_TIMEOUT_MS) {
            peer.first { it != null }
            true
        } ?: false

    internal suspend fun read() =
        wire.incoming.collect { raw ->
            require(raw.isNotEmpty() && raw.size <= CHUNK + 16)
            val input = Buffer().write(raw)
            val type = input.readByte().toInt()
            if (type == HELLO) {
                val value = input.readByte().toInt()
                require(value in 0..1 && input.exhausted() && peer.compareAndSet(null, value == 1))
            } else {
                require(peer.value != null)
                val id = input.readInt()
                require(id > 0)
                when (type) {
                    OFFER -> {
                        readOffer(id, input)
                    }

                    DATA -> {
                        readData(id, input)
                    }

                    ABORT -> {
                        lock.withLock {
                            require(input.exhausted())
                            if (incoming?.offer?.id == id) clearIncoming()
                        }
                    }

                    ACK, ACCEPT, DECLINE -> {
                        val reply =
                            if (type == ACK) {
                                input.readInt()
                            } else if (type == ACCEPT) {
                                0
                            } else {
                                -1
                            }
                        require(input.exhausted())
                        if (sending.isLocked) replies.trySend(id to reply)
                    }

                    else -> {
                        error("Unknown exchange frame")
                    }
                }
            }
        }

    suspend fun respond(offer: ExchangeOffer, accept: Boolean): Boolean =
        lock.withLock {
            val current = incoming?.takeIf { it.offer === offer && it.data == null } ?: return@withLock false
            offerState.value = null
            if (!accept || (offer.kind == ExchangeKind.Png && !pngAllowed())) {
                clearIncoming()
                packet(DECLINE) { writeInt(offer.id) }
            } else {
                current.data = Buffer()
                packet(ACCEPT) { writeInt(offer.id) }.also { if (!it) clearIncoming() }
            }
        }

    fun consume(value: ReceivedExchange): Boolean {
        if (value.offer.kind == ExchangeKind.Png && !pngAllowed()) {
            receivedState.compareAndSet(value, null)
            return false
        }
        return receivedState.compareAndSet(value, null)
    }

    suspend fun send(content: ExchangeContent): ExchangeResult {
        val kind = content.kind
        if (kind == ExchangeKind.Png && !pngAllowed()) return ExchangeResult.Declined
        if (content.bytes.size !in 1..kind.maxBytes || peer.value == null) return ExchangeResult.Failed
        if (!sending.tryLock()) return ExchangeResult.Busy
        val id = ++counter
        sendingState.value = true
        var sent = false
        return try {
            while (replies.tryReceive().isSuccess) Unit
            val bytes = content.bytes.toByteString()
            sent =
                packet(OFFER) {
                    writeInt(id).writeByte(kind.wireId).writeInt(bytes.size)
                    writeByte(0).write(bytes.sha256()) // Clipboard records never include a file name.
                }
            if (!sent) return ExchangeResult.Failed
            when (reply(id, OFFER_TIMEOUT_MS)) {
                0 -> {
                    Unit
                }

                -1 -> {
                    sent = false
                    return ExchangeResult.Declined
                }

                else -> {
                    return ExchangeResult.Failed
                }
            }
            var offset = 0
            while (offset < bytes.size) {
                if (kind == ExchangeKind.Png && !pngAllowed()) return ExchangeResult.Declined
                val end = minOf(offset + CHUNK, bytes.size)
                if (!packet(DATA) { writeInt(id).writeInt(offset).write(bytes.substring(offset, end)) }) return ExchangeResult.Failed
                if (reply(id, IO_TIMEOUT_MS) != end) return ExchangeResult.Failed
                offset = end
            }
            sent = false
            ExchangeResult.Delivered
        } finally {
            if (sent) packet(ABORT) { writeInt(id) }
            sendingState.value = false
            sending.unlock()
        }
    }

    private suspend fun reply(id: Int, timeout: Long): Int? =
        withTimeoutOrNull(timeout) {
            var frame = replies.receiveCatching().getOrNull()
            while (frame != null && frame.first != id) frame = replies.receiveCatching().getOrNull()
            frame?.second
        }

    private suspend fun readOffer(id: Int, input: Buffer) =
        lock.withLock {
            val kind =
                input.readByte().toInt().let { id -> ExchangeKind.entries.firstOrNull { it.wireId == id } }
                    ?: error("Unknown exchange type")
            val count = input.readInt()
            val name = input.readByteArray(input.readByte().toLong() and 255).decodeToString(throwOnInvalidSequence = true)
            val digest = input.readByteString(32)
            require(input.exhausted())
            if ((kind == ExchangeKind.Png && !pngAllowed()) || incoming != null || receivedState.value != null || name.isNotEmpty() || count !in 1..kind.maxBytes) {
                packet(DECLINE) { writeInt(id) }
            } else {
                val offer = ExchangeOffer(id, kind, count)
                if (autoSyncState.value) {
                    incoming = Incoming(offer, digest, Buffer())
                    if (!packet(ACCEPT) { writeInt(id) }) clearIncoming()
                } else {
                    incoming = Incoming(offer, digest)
                    offerState.value = offer
                }
            }
        }

    private suspend fun readData(id: Int, input: Buffer) =
        lock.withLock {
            val current = incoming?.takeIf { it.offer.id == id } ?: return@withLock
            if (current.offer.kind == ExchangeKind.Png && !pngAllowed()) {
                clearIncoming()
                packet(ABORT) { writeInt(id) }
                return@withLock
            }
            val data = current.data ?: error("Content received before consent")
            val offset = input.readInt()
            require(offset.toLong() == data.size && input.size in 1..CHUNK.toLong() && data.size + input.size <= current.offer.bytes)
            data.writeAll(input)
            val written = data.size.toInt()
            if (written == current.offer.bytes) {
                val blob = data.readByteString()
                require(blob.sha256() == current.hash) { "Exchange digest mismatch" }
                receivedState.value = ReceivedExchange(current.offer, blob.toByteArray())
                clearIncoming()
            }
            packet(ACK) { writeInt(id).writeInt(written) }
        }

    private fun clearIncoming() {
        incoming = null
        offerState.value = null
    }

    private fun packet(type: Int, body: Buffer.() -> Unit): Boolean =
        wire.isOpen && runCatching { wire.send(Buffer().writeByte(type).apply(body).readByteArray()) }.getOrDefault(false)

    internal fun close() {
        peer.value = null
        offerState.value = null
        receivedState.value = null
        replies.close()
        wire.close()
    }
}

private const val ECHO_SUPPRESS_WINDOW_MS = 1_500L

internal suspend fun serveSessionExchange(
    wire: AnkiDataChannel,
    published: MutableStateFlow<SessionExchange?>,
    waitOpen: Boolean = false,
    initialAutoSync: Boolean = false,
    pngAllowed: () -> Boolean = { true },
) {
    val connection = SessionExchange(wire, initialAutoSync, pngAllowed)
    try {
        if (waitOpen && withTimeoutOrNull(IO_TIMEOUT_MS) {
                while (!wire.isOpen) kotlinx.coroutines.delay(20)
                true
            } != true
        ) {
            return
        }
        if (!connection.start()) return
        kotlinx.coroutines.coroutineScope {
            val reader = launch { connection.read() }
            try {
                if (connection.awaitPeer()) {
                    published.value = connection
                    reader.join()
                }
            } finally {
                reader.cancel()
            }
        }
    } catch (e: CancellationException) {
        throw e
    } catch (_: Exception) {
        // Malformed/closed optional channel must not take down video or input.
    } finally {
        published.compareAndSet(connection, null)
        connection.close()
    }
}
