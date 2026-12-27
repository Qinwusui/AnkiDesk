package io.github.ankidesk.ui.app

import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okio.Buffer
import okio.Path.Companion.toPath
import platform.Foundation.NSTemporaryDirectory
import io.github.ankidesk.session.FileWire
import kotlin.test.*
import kotlin.uuid.Uuid

class AppleTransferTest {
    @Test fun androidWireEncoding() {
        val bytes = Buffer().apply { writeUTF("A\u0000中😀") }
        assertEquals("000c41c080e4b8adeda0bdedb880", bytes.snapshot().hex())
        assertEquals("A\u0000中😀", bytes.readUTF())
        assertEquals("é", normalizedFilename("e\u0301"))
        assertFails { Buffer().apply { writeShort(2); writeShort(0xc081) }.readUTF() }
        assertFalse(validComponent("../secret"))
    }

    @Test fun resumeAndPublishWithoutOverwrite() = runBlocking<Unit> {
        val root = NSTemporaryDirectory().toPath() / Uuid.random().toString()
        val name = "文档😀.txt"
        val data = ByteArray(716801) { (it % 197).toByte() }
        val store = AppleStorage(root) { 10 * GIB }
        val journal = TransferJournal(TransferFile(root))
        val task = FileTask(Uuid.random().toString(), "peer", name, true, sources = listOf("batch/$name"),
            destination = "Inbox", localKey = Uuid.random().toString(), approved = true)
        try {
            fs.createDirectories(root / "Outbox" / "batch")
            fs.write(root / "Outbox" / "batch" / name) { write(data) }
            fs.write(root / "Inbox" / name) { writeUtf8("original") }
            journal.persist(TransferBoard(tasks = listOf(task)))
            assertEquals(task, journal.load().tasks.single())
            val partial = store.stage("Inbox", task.localKey + "-0")
            partial.appendVerified(0) { it.write(data, 0, 98765) }
            val a = Channel<ByteArray>(40)
            val b = Channel<ByteArray>(40)
            var first = true
            fun wire(tx: Channel<ByteArray>, rx: Channel<ByteArray>) = object : FileWire {
                override suspend fun send(bytes: ByteArray) {
                    if (first && bytes[0].toInt() == 6) {
                        val frame = Buffer().write(bytes); frame.skip(5)
                        assertEquals(98765L, frame.readLong()); first = false
                    }
                    tx.send(bytes)
                }
                override suspend fun receive() = rx.receive()
            }
            withTimeout(15000) {
                coroutineScope {
                    val sender = async {
                        FileStream(wire(a, b), store, { 0 }) { _, _, _, _ -> }.send(task, indexSources(store, task.sources)) { fail() }
                    }
                    val receiver = wire(b, a)
                    val offer = receiver.readOffer()
                    Receipt(journal.receipt(task)).use {
                        FileStream(receiver, store, { 0 }) { _, _, _, _ -> }.receive(
                            task.copy(outgoing = false, total = offer.size, entries = offer.entries, manifest = offer.hash), it,
                        ) {}
                    }
                    sender.await()
                }
            }
            assertFalse(first)
            assertFalse(partial.present())
            assertEquals("original", fs.read(root / "Inbox" / name) { readUtf8() })
            assertContentEquals(data, fs.read(root / "Inbox" / "文档😀 (1).txt") { readByteArray() })
            Receipt(journal.receipt(task)).use { assertEquals(1, it.count) }
            assertFails { store.createFolder("Inbox", "Inbox/..", "outside") }
        } finally { fs.deleteRecursively(root) }
    }
}
