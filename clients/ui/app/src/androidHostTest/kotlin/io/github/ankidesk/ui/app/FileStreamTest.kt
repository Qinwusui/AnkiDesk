package io.github.ankidesk.ui.app

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assume.assumeTrue
import io.github.ankidesk.crypto.secureRandomBytes
import io.github.ankidesk.domain.session.AccountSessionCredential
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.session.FileTransport
import io.github.ankidesk.session.FileWire
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.WebRtcEngine
import io.github.ankidesk.webrtc.extractSha256Fingerprint
import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import java.util.UUID
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class FileStreamTest {
    private val disk = FileTestStorage

    private fun testDir(block: suspend (File) -> Unit) =
        runBlocking(Dispatchers.IO) {
            val root = Files.createTempDirectory("ad-test-").toFile().canonicalFile
            try {
                withTimeout(120_000) { block(root) }
            } finally {
                root.deleteRecursively()
            }
            Unit
        }

    @Test fun filesFoldersEmptyFoldersAndNameCollisions() =
        testDir { root ->
            val from = root.resolve("照片").apply { mkdir() }
            from.resolve("empty").mkdir()
            from.resolve("notes.txt").writeText("Testing mixed 中文 😀")
            root.resolve("empty-file").createNewFile()
            from.resolve("data").writeBytes(ByteArray(3_500_173) { (it % 253).toByte() })
            val target = root.resolve("inbox").apply { mkdir() }
            target.resolve("照片").mkdir()
            target.resolve("照片/notes.txt").writeText("keep")
            val job = TransferFixture(root, listOf(from, root.resolve("empty-file")))
            job.transfer()
            assertTrue(target.resolve("照片 (1)/empty").isDirectory)
            assertContentEquals(hashFile(from.resolve("data")), hashFile(target.resolve("照片 (1)/data")))
            assertEquals("keep", target.resolve("照片/notes.txt").readText())
            assertEquals(from.resolve("notes.txt").readText(), target.resolve("照片 (1)/notes.txt").readText())
            assertTrue(target.resolve("empty-file").isFile)
            assertTrue(job.maxFrame <= 16 * 1024)
            job.transfer()
            assertFalse(target.resolve("照片 (2)").exists())
        }

    @Test fun corruptedChunkNeverPublishesAndRestartResumesVerifiedPrefix() =
        testDir { root ->
            val first = root.resolve("one").apply { writeText("ok") }
            val source = root.resolve("large").apply { writeBytes(ByteArray(1_300_000) { (it % 197).toByte() }) }
            val f = TransferFixture(root, listOf(first, source))
            f.damageAt = 32
            val error = assertFailsWith<LocalPause> { f.transfer() }
            assertEquals("checksum", error.reason)
            assertTrue(f.target.resolve("one").isFile)
            assertFalse(f.target.resolve("large").exists())
            val partial = f.target.listFiles()!!.single { it.name.endsWith(".partial") }
            val offset = partial.length()
            assertTrue(offset > 0)
            val resumed = TransferFixture(root, listOf(first, source), f.id, f.key)
            resumed.transfer()
            assertEquals(source.length() - offset, resumed.payload)
            assertTrue(resumed.transmitted < source.length())
            assertContentEquals(hashFile(source), hashFile(f.target.resolve("large")))
            assertFalse(partial.exists())
            assertEquals(2, f.target.listFiles()!!.size)
        }

    @Test fun changedPrefixDoesNotAppendAndInsufficientSpaceRejects() =
        testDir { root ->
            val source = root.resolve("video").apply { writeBytes(ByteArray(98_765) { 7 }) }
            val f = TransferFixture(root, listOf(source))
            f.damageAt = 4
            assertFailsWith<LocalPause> { f.transfer() }
            val part = f.target.listFiles()!!.single()
            RandomAccessFile(part, "rw").use { it.write(44) }
            assertEquals("changed", assertFailsWith<LocalPause> { f.transfer() }.reason)
            assertFalse(f.target.resolve("video").exists())
            f.storage =
                object : TransferStorage by disk {
                    override fun available(ref: String) = RESERVE_BYTES
                }
            assertEquals("space", assertFailsWith<LocalPause> { f.transfer() }.reason)
        }

    @Test fun traversalReservedNamesAndOutOfRootParentsRejected() =
        testDir { root ->
            for (name in listOf(
                "",
                "a/b",
                "..",
                "abc.",
                "\\file",
                "CON",
                "nul.txt",
                "COM1",
                "abc:foo",
                "\u0000",
            )) {
                assertFalse(validComponent(name))
            }
            val outside = root.resolve("sibling").apply { mkdir() }
            val inside = root.resolve("inbox").apply { mkdir() }
            assertFailsWith<IllegalArgumentException> { disk.createFolder(inside.path, outside.path, "test") }
            assertFalse(outside.resolve("test").exists())
            val m = ManifestBuilder()
            assertFailsWith<IllegalArgumentException> { m.append(0, LocalItem("", "a", false, 12, 1), false) }
        }

    @Test fun trustQuotaUploadDownloadLimitAndDurableRestart() =
        testDir { root ->
            val trust = InboxTrust("directory", 100, 9 * GIB)
            assertEquals(null, trust.charge(GIB + 1, 100))
            assertEquals(10 * GIB, trust.charge(GIB, 100)?.used)
            assertEquals(1L, trust.charge(1, 101)?.used)
            assertEquals(0L, effectiveLimit(0, 0, null))
            assertEquals(128L * 1024, effectiveLimit(MIB, 2 * MIB, 300))
            assertEquals(12000L, effectiveLimit(12000, 2 * MIB, 0))
            val t = FileTask("id", "peer", "name", true, total = 10 * GIB, bytes = 6 * GIB, phase = TransferPhase.Transferring)
            TransferJournal(root).persist(TransferBoard(tasks = listOf(t), trusted = mapOf("peer" to trust)))
            val reopened = TransferJournal(root).load().reopened()
            assertEquals(TransferPhase.Paused, reopened.tasks.single().phase)
            assertEquals(6 * GIB, reopened.tasks.single().bytes)
            assertEquals(trust, reopened.trusted["peer"])
            assertEquals("10.0 GiB", humanBytes(t.total))
        }

    @Test fun defaultAutoReceiveDestinationAcceptsWithoutManualConsent() =
        testDir { root ->
            val src = root.resolve("auto-hello.txt").apply { writeText("direct receive 中文") }
            val inbox = root.resolve("auto-inbox").apply { mkdir() }
            val sendJournal = root.resolve("send-journal").apply { mkdir() }
            val recvJournal = root.resolve("recv-journal").apply { mkdir() }
            val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
            val bus = FakeFileTransferBus()
            val pair = FakeFileWebRtcPair()
            val sender =
                StreamTransfers(
                    FileTransport(bus.endpoint("send", "recv"), pair.engine(true), localId = { "send" }),
                    disk,
                    sendJournal,
                    scope,
                    { null },
                )
            val receiver =
                StreamTransfers(
                    FileTransport(bus.endpoint("recv", "send"), pair.engine(false), localId = { "recv" }),
                    disk,
                    recvJournal,
                    scope,
                    { null },
                    defaultAutoReceiveDestination = { inbox.path },
                )
            try {
                sender.queue("recv", listOf(src.path), paste = false)
                withTimeout(15_000) {
                    sender.board.first { b -> b.tasks.singleOrNull()?.phase == TransferPhase.Complete }
                    receiver.board.first { b -> b.tasks.singleOrNull()?.phase == TransferPhase.Complete }
                }
                val received = receiver.board.value.tasks.single()
                assertTrue(received.approved)
                assertFalse(received.trusted)
                assertEquals(inbox.path, received.destination)
                assertTrue(receiver.board.value.trusted.isEmpty())
                assertEquals(src.readText(), inbox.resolve("auto-hello.txt").readText())
            } finally {
                sender.close()
                receiver.close()
                scope.cancel()
            }
        }

    @Test fun optInLargeAndManyFiles() {
        assumeTrue(System.getenv("ANKIDESK_LARGE_TRANSFER_TEST") == "1")
        runBlocking(Dispatchers.IO) {
            val root = Files.createTempDirectory("ad-stream-acceptance-").toFile().canonicalFile
            try {
                require(root.usableSpace > 13 * GIB)
                val source = root.resolve("ten-gib.bin")
                RandomAccessFile(source, "rw").use {
                    it.setLength(10 * GIB + 123)
                    it.seek(4 * GIB + 10)
                    it.write(77)
                    it.seek(10 * GIB + 122)
                    it.write(99)
                }
                val f = TransferFixture(root, listOf(source))
                f.transfer()
                val target = f.target.resolve(source.name)
                assertEquals(10 * GIB + 123, target.length())
                assertContentEquals(hashFile(source), hashFile(target))
                assertTrue(target.delete() && source.delete())
                val many = root.resolve("many").apply { mkdir() }
                repeat(10_000) { many.resolve("f-$it").writeText("文档-$it") }
                TransferFixture(root, listOf(many)).transfer()
                val copies = f.target.resolve("many")
                assertEquals(10_000, copies.listFiles()!!.size)
                repeat(10_000) { assertEquals("文档-$it", copies.resolve("f-$it").readText()) }
            } finally {
                root.deleteRecursively()
            }
        }
    }
}

private class TransferFixture(
    val root: File,
    val files: List<File>,
    val id: String = UUID.randomUUID().toString(),
    val key: String = UUID.randomUUID().toString(),
) {
    var damageAt = 0
    var maxFrame = 0
    var transmitted = 0L
    var payload = 0L
    var storage: TransferStorage = FileTestStorage
    val target = root.resolve("inbox").apply { mkdirs() }

    suspend fun transfer() =
        coroutineScope {
            val forward = Channel<ByteArray>(40)
            val reverse = Channel<ByteArray>(40)
            val a =
                object : FileWire {
                    override suspend fun receive() = reverse.receive()

                    override suspend fun send(bytes: ByteArray) {
                        maxFrame = maxOf(bytes.size, maxFrame)
                        transmitted += bytes.size
                        if (bytes.first().toInt() == 6) payload += bytes.size - 45
                        if (bytes.size > 1024 && --damageAt == 0) bytes[bytes.lastIndex] = (bytes.last() + 1).toByte()
                        forward.send(bytes)
                    }
                }
            val b =
                object : FileWire {
                    override suspend fun receive() = forward.receive()

                    override suspend fun send(bytes: ByteArray) = reverse.send(bytes)
                }
            val task =
                FileTask(
                    id,
                    "peer",
                    files.first().name,
                    true,
                    sources = files.map { it.path },
                    destination = target.path,
                    localKey = key,
                    approved = true,
                )
            val sender =
                async {
                    FileStream(
                        a,
                        storage,
                        { 0 },
                    ) { _, _, _, _ -> }.send(task, indexSources(storage, task.sources)) { error("not a paste") }
                }
            val receiver =
                async {
                    val offer = b.readOffer()
                    Receipt(TransferJournal(root).receipt(task)).use {
                        FileStream(b, storage, {
                            0
                        }) { _, _, _, _ -> }.receive(
                            task.copy(outgoing = false, entries = offer.entries, manifest = offer.hash, total = offer.size),
                            it,
                        ) {}
                    }
                }
            sender.await()
            receiver.await()
        }
}

private class FakeFileTransferBus {
    private val flows = mapOf("send" to MutableSharedFlow<SignalingEvent>(16, 64), "recv" to MutableSharedFlow<SignalingEvent>(16, 64))
    private val routes = mutableMapOf<String, Int>()
    private val secrets = mutableMapOf<String, ByteArray>()

    fun endpoint(local: String, peer: String): SignalingService =
        object : SignalingService {
            override val connected: StateFlow<Boolean> = MutableStateFlow(true)
            override val events: Flow<SignalingEvent> = flows.getValue(local).asSharedFlow()

            override fun start() = Unit

            override fun stop() = Unit

            override suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String) = Unit

            override suspend fun requestFileTransfer(sessionId: String, targetDeviceId: String, route: Int) {
                routes[sessionId] = route
                secrets[sessionId] = secureRandomBytes(32)
                flows.getValue(targetDeviceId).emit(SignalingEvent.IncomingConnect(sessionId, local, route))
            }

            override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) = Unit

            override suspend fun acceptConnectionWithAccountAuth(sessionId: String) {
                val route = routes.getValue(sessionId)
                val secret = secrets.getValue(sessionId)
                val ice = listOf(IceServerConfig(listOf("stun:127.0.0.1:3478"), "", ""))
                flows.getValue(peer).emit(
                    SignalingEvent.SessionReady(sessionId, ice, AccountSessionCredential(secret.copyOf()), transferRoute = route, peerDeviceId = local),
                )
                flows.getValue(local).emit(
                    SignalingEvent.SessionReady(sessionId, ice, AccountSessionCredential(secret.copyOf()), transferRoute = route, peerDeviceId = peer),
                )
            }

            override suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String) {
                flows.getValue(peer).emit(SignalingEvent.RemoteSdp(sessionId, type, sdp))
            }

            override suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

            override suspend fun sendSessionEnd(sessionId: String) {
                flows.getValue(peer).emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.PeerClosed))
            }

            override suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int) = Unit
        }
}

private class FakeFileWebRtcPair {
    var senderPc: FakeFilePeer? = null
    var receiverPc: FakeFilePeer? = null

    fun engine(isSender: Boolean): WebRtcEngine =
        object : WebRtcEngine {
            override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
                FakeFilePeer(this@FakeFileWebRtcPair, isSender).also { if (isSender) senderPc = it else receiverPc = it }
        }
}

private class FakeFilePeer(private val pair: FakeFileWebRtcPair, private val isSender: Boolean) : AnkiPeerConnection {
    private val evFlow = MutableSharedFlow<PeerEvent>(extraBufferCapacity = 64)
    private var localSdp: String? = null
    private var remoteSdp: String? = null
    private val fp = if (isSender) "aa:aa:aa:aa" else "bb:bb:bb:bb"
    private val sendCh = Channel<ByteArray>(Channel.BUFFERED)
    private val recvCh = Channel<ByteArray>(Channel.BUFFERED)
    override val events: Flow<PeerEvent> = evFlow.asSharedFlow()
    override val localFingerprint: String? get() = extractSha256Fingerprint(localSdp)
    override val remoteFingerprint: String? get() = extractSha256Fingerprint(remoteSdp)

    private fun channel(label: String, outgoing: Channel<ByteArray>, incoming: Channel<ByteArray>) =
        object : AnkiDataChannel {
            override val label = label
            override val incoming: Flow<ByteArray> = incoming.receiveAsFlow()
            override var isOpen = true

            override fun send(data: ByteArray): Boolean = isOpen && outgoing.trySend(data.copyOf()).isSuccess

            override fun close() {
                isOpen = false
                outgoing.close()
            }
        }

    private var createdChannel: AnkiDataChannel? = null

    override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel =
        channel(label, sendCh, recvCh).also { createdChannel = it }

    override suspend fun createOffer(): String = "v=0\r\na=fingerprint:sha-256 $fp\r\n"

    override suspend fun createAnswer(): String = "v=0\r\na=fingerprint:sha-256 $fp\r\n"

    override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) {
        localSdp = sdp
        if (!isSender && type == SignalingSdpType.Answer) {
            val s = pair.senderPc!!
            evFlow.tryEmit(PeerEvent.DataChannelOpened(channel("file-stream", s.recvCh, s.sendCh)))
        }
    }

    override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) {
        remoteSdp = sdp
        if (isSender && type == SignalingSdpType.Answer) {
            createdChannel?.let { evFlow.tryEmit(PeerEvent.DataChannelOpened(it)) }
        }
    }

    override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit

    override fun attachScreenVideoTrack(fps: Int) = null

    override fun close() {
        sendCh.close()
        recvCh.close()
    }
}
