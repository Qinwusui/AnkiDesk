package io.github.ankidesk.ui.app

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.session.FileWire
import io.github.ankidesk.session.TransferInterrupted
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.nio.channels.Channels
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.StandardOpenOption
import java.security.MessageDigest
import java.util.UUID

private const val OFFER = 1
private const val ACCEPT = 2
private const val BEGIN = 3
private const val META = 4
private const val RESUME = 5
private const val DATA = 6
private const val END_FILE = 7
private const val ACK = 8
private const val FINISH = 9
private const val RECEIVED = 10
private const val CLOSE = 11
private const val STOP = 12
private const val ALREADY_COMPLETE = 13
private const val PAYLOAD = 16 * 1024 - 64
private const val ACK_EVERY = 12
private const val WINDOW = 36
internal const val MAX_WAIT = 180_000L

internal class PeerStop(val reason: String) : Exception(reason)

internal class LocalPause(val reason: String) : Exception(reason)

internal data class BatchOffer(val id: String, val summary: String, val entries: Int, val size: Long, val hash: String, val paste: Boolean)

private fun encode(code: Int, block: DataOutputStream.() -> Unit = {}): ByteArray {
    val bytes = ByteArrayOutputStream()
    DataOutputStream(bytes).use {
        it.writeByte(code)
        it.block()
    }
    return bytes.toByteArray()
}

internal fun FileEntry.metadata(): ByteArray =
    encode(META) {
        writeInt(parent)
        writeUTF(item.name)
        writeBoolean(item.folder)
        writeLong(item.size)
        writeLong(item.modified)
    }

private fun DataInputStream.hash(): ByteArray = ByteArray(32).also { readFully(it) }

private fun digest() = MessageDigest.getInstance("SHA-256")

private fun packet(data: ByteArray, expected: Int): DataInputStream {
    require(data.size in 1..16 * 1024 + 16)
    val input = DataInputStream(ByteArrayInputStream(data))
    val code = input.readUnsignedByte()
    if (code == STOP) {
        throw PeerStop(
            when (input.readUnsignedByte()) {
                1 -> "pause"
                2 -> "cancel"
                3 -> "busy"
                else -> "retry"
            },
        )
    }
    require(code == expected) { "Unexpected file frame" }
    return input
}

internal suspend fun FileWire.stopTransfer(reason: String) =
    withContext(NonCancellable) {
        withTimeoutOrNull(500) {
            runCatching {
                send(
                    encode(STOP) {
                        writeByte(
                            when (reason) {
                                "pause" -> 1
                                "cancel" -> 2
                                "busy" -> 3
                                else -> 4
                            },
                        )
                    },
                )
            }
            delay(60)
        }
    }

internal suspend fun FileWire.completedOffer() {
    send(encode(ALREADY_COMPLETE))
    withTimeoutOrNull(5_000) { next(CLOSE) }
}

private suspend fun FileWire.next(code: Int): DataInputStream = packet(receive(), code)

internal suspend fun FileWire.readOffer(): BatchOffer {
    val data = withTimeoutOrNull(15_000) { next(OFFER) } ?: throw TransferInterrupted()
    val offer = with(data) { BatchOffer(readUTF(), readUTF(), readInt(), readLong(), readUTF(), readBoolean()) }
    require(UUID.fromString(offer.id).toString() == offer.id && offer.hash.matches(Regex("[0-9a-f]{64}")))
    require(offer.size >= 0 && offer.entries in 1..MAX_ENTRIES && validComponent(offer.summary) && data.available() == 0)
    return offer
}

/** Limit in-flight messages independently from WebRTC's buffered amount, including tiny files. */
private class WindowedOutput(val wire: FileWire) {
    private var sent = 0L
    private var acknowledged = 0L

    suspend fun put(bytes: ByteArray) {
        if (sent - acknowledged >= WINDOW) ack()
        wire.send(bytes)
        sent++
    }

    private suspend fun ack() {
        val count = wire.next(ACK).readLong()
        require(count == acknowledged + ACK_EVERY && count <= sent)
        acknowledged = count
    }

    suspend fun drain() {
        while (sent - acknowledged >= ACK_EVERY) ack()
    }
}

private class WindowedInput(val wire: FileWire) {
    private var seen = 0L

    suspend fun consumed() {
        seen++
        if (seen % ACK_EVERY == 0L) wire.send(encode(ACK) { writeLong(seen) })
    }
}

/** Smooth chunks, not files. The receiver paces its acknowledgements, which limits the peer's window. */
internal class FilePacer(private val limit: () -> Long) {
    private var due = 0L

    suspend fun acquire(bytes: Int) {
        val rate = limit()
        if (rate <= 0) {
            due = 0
            return
        }
        val now = System.nanoTime()
        due = maxOf(due, now) + bytes * 1_000_000_000L / rate
        val wait = (due - now) / 1_000_000L
        if (wait > 0) delay(wait)
    }
}

internal class FileStream(
    private val wire: FileWire,
    private val store: TransferStorage,
    private val limit: () -> Long,
    private val progress: (index: Int, name: String, bytes: Long, checking: Boolean) -> Unit,
) {
    private val pacer = FilePacer(limit)
    private val tx = WindowedOutput(wire)
    private val rx = WindowedInput(wire)
    private var transferred = 0L

    suspend fun send(task: FileTask, manifest: FileManifest, confirm: suspend (String) -> Unit) {
        val entries = manifest.entries
        wire.send(
            encode(OFFER) {
                writeUTF(task.id)
                writeUTF(entries.first().item.name)
                writeInt(entries.size)
                writeLong(manifest.total)
                writeUTF(manifest.hash)
                writeBoolean(task.paste)
            },
        )
        val response = withTimeoutOrNull(MAX_WAIT + 5_000) { wire.receive() } ?: throw LocalPause("timeout")
        if (response.contentEquals(encode(ALREADY_COMPLETE))) {
            wire.send(encode(CLOSE))
            return
        }
        val label = packet(response, ACCEPT).readUTF()
        require(label.length <= 1024 && label.none { it.isISOControl() })
        if (task.paste && (!task.approved || task.targetLabel != label)) confirm(label)
        wire.send(encode(BEGIN))
        for (entry in entries) tx.put(entry.metadata())
        tx.drain()
        val resume = wire.next(RESUME)
        val start = resume.readInt()
        val offset = resume.readLong()
        val prefix = resume.hash()
        require(start in 0..entries.size && offset in 0..(entries.getOrNull(start)?.item?.size ?: 0L))
        transferred = entries.take(start).sumOf { it.item.size }
        for (i in start until entries.size) {
            val item = entries[i].item
            if (!item.folder) sendFile(i, item, if (i == start) offset else 0L, prefix)
        }
        tx.drain()
        wire.send(encode(FINISH))
        wire.next(RECEIVED)
        wire.send(encode(CLOSE))
    }

    private suspend fun sendFile(index: Int, item: LocalItem, offset: Long, prefix: ByteArray) {
        val hash = digest()
        val bytes = ByteArray(PAYLOAD)
        val source = store.item(item.ref)
        require(!source.folder && source.size == item.size && source.modified == item.modified) { "Source changed" }
        store.read(item.ref).buffered(128 * 1024).use { input ->
            var position = 0L
            val before = digest()
            if (offset > 0) progress(index, item.name, transferred, true)
            while (position < offset) {
                currentCoroutineContext().ensureActive()
                val n = input.read(bytes, 0, minOf(offset - position, bytes.size.toLong()).toInt())
                require(n > 0)
                before.update(bytes, 0, n)
                hash.update(bytes, 0, n)
                position += n
            }
            if (offset > 0 && !MessageDigest.isEqual(before.digest(), prefix)) throw LocalPause("changed")
            transferred += offset
            val chunk = digest()
            while (position < item.size) {
                currentCoroutineContext().ensureActive()
                val n = input.read(bytes, 0, minOf(item.size - position, bytes.size.toLong()).toInt())
                require(n > 0) { "Source shortened" }
                pacer.acquire(n)
                hash.update(bytes, 0, n)
                chunk.update(bytes, 0, n)
                tx.put(
                    encode(DATA) {
                        writeInt(index)
                        writeLong(position)
                        write(chunk.digest())
                        write(bytes, 0, n)
                    },
                )
                position += n
                transferred += n
                progress(index, item.name, transferred, false)
            }
            if (input.read() != -1 || store.item(item.ref).modified != source.modified) throw LocalPause("changed")
        }
        tx.put(
            encode(END_FILE) {
                writeInt(index)
                write(hash.digest())
            },
        )
    }

    suspend fun receive(task: FileTask, receipt: Receipt, onVerified: () -> Unit = {}, onPublished: (String) -> Unit) {
        val root = task.destination
        require(task.approved && root.isNotEmpty())
        val label = if (task.paste) store.folderLabel(root).take(1024) else ""
        wire.send(encode(ACCEPT) { writeUTF(label) })
        withTimeoutOrNull(MAX_WAIT + 5_000) { wire.next(BEGIN) } ?: throw LocalPause("timeout")
        val manifest = receiveManifest(task)
        val start = receipt.count
        require(start <= manifest.entries.size)
        transferred = manifest.entries.take(start).sumOf { it.item.size }
        val resumeItem = manifest.entries.getOrNull(start)?.item
        val stage = if (resumeItem != null && !resumeItem.folder) store.stage(root, task.localKey + "-" + start) else null
        val offset = stage?.length() ?: 0L
        require(offset in 0..(resumeItem?.size ?: 0L))
        if (store.available(root) - RESERVE_BYTES < manifest.total - transferred - offset) throw LocalPause("space")
        progress(start, resumeItem?.name.orEmpty(), transferred + offset, true)
        val prefix = if (stage != null && offset > 0) hashFile(stage) else digest().digest()
        wire.send(
            encode(RESUME) {
                writeInt(start)
                writeLong(offset)
                write(prefix)
            },
        )
        transferred += offset
        for (i in start until manifest.entries.size) {
            currentCoroutineContext().ensureActive()
            val entry = manifest.entries[i]
            val parent = receipt.parent(root, entry.parent)
            val item = entry.item
            val saved =
                if (item.folder) {
                    store.createFolder(root, parent, item.name)
                } else {
                    val part = store.stage(root, task.localKey + "-" + i)
                    receiveFile(i, item, part, if (i == start) offset else 0L, root, parent)
                }
            receipt.commit(item.folder, saved)
            if (entry.parent < 0) onPublished(saved)
            if (!item.folder) rx.consumed()
        }
        wire.next(FINISH)
        onVerified()
        wire.send(encode(RECEIVED))
        // A lost final receipt is harmless: a repeated offer with the same ID is idempotent.
        withTimeoutOrNull(5_000) { wire.next(CLOSE) }
    }

    private suspend fun receiveManifest(task: FileTask): FileManifest {
        val builder = ManifestBuilder()
        repeat(task.entries) {
            val meta = wire.next(META)
            with(meta) {
                val parent = readInt()
                val name = readUTF()
                if (it == 0) require(name == task.name)
                builder.append(parent, LocalItem("", name, readBoolean(), readLong(), readLong()), false)
                require(available() == 0)
            }
            rx.consumed()
        }
        val manifest = builder.finish()
        require(manifest.total == task.total && manifest.hash == task.manifest)
        return manifest
    }

    private suspend fun receiveFile(index: Int, item: LocalItem, part: File, offset: Long, root: String, parent: String): String {
        require(part.length() == offset && !Files.isSymbolicLink(part.toPath()))
        var position = offset
        val chunk = digest()
        FileChannel.open(part.toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS).use { file ->
            require(file.size() == offset)
            file.position(offset)
            val out = Channels.newOutputStream(file).buffered(128 * 1024)
            try {
                while (position < item.size) {
                    val data = wire.next(DATA)
                    require(data.readInt() == index && data.readLong() == position)
                    val expected = data.hash()
                    val n = data.available()
                    require(n in 1..PAYLOAD && n <= item.size - position)
                    val bytes = ByteArray(n).also { data.readFully(it) }
                    if (!MessageDigest.isEqual(chunk.digest(bytes), expected)) throw LocalPause("checksum")
                    if (position / (4 * MIB) != (position + n) / (4 * MIB) && store.available(
                            root,
                        ) < RESERVE_BYTES + n
                    ) {
                        throw LocalPause("space")
                    }
                    pacer.acquire(n)
                    out.write(bytes)
                    position += n
                    transferred += n
                    progress(index, item.name, transferred, false)
                    rx.consumed()
                }
            } finally {
                out.flush()
                file.force(true)
            }
        }
        val end = wire.next(END_FILE)
        require(end.readInt() == index)
        val expected = end.hash()
        progress(index, item.name, transferred, true)
        if (part.length() != item.size || !MessageDigest.isEqual(hashFile(part), expected)) {
            part.delete()
            throw LocalPause("checksum")
        }
        return store.publish(root, parent, item.name, part, expected)
    }
}
