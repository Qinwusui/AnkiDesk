@file:OptIn(kotlinx.cinterop.ExperimentalForeignApi::class, kotlinx.cinterop.BetaInteropApi::class)

package io.github.ankidesk.ui.app

import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.serialization.json.Json
import okio.*
import okio.Path.Companion.toPath
import platform.Foundation.*
import kotlin.uuid.Uuid

internal val fs = FileSystem.SYSTEM
internal actual open class TransferFile(val path: Path)
internal actual abstract class TransferInput(val path: Path)
internal actual fun TransferInput.asBufferedSource(): BufferedSource = fs.source(path).buffer()
internal actual fun TransferFile.present() = fs.exists(path)
internal actual fun TransferFile.discard() { fs.delete(path) }
internal actual fun TransferFile.byteCount() = fs.metadataOrNull(path)?.size ?: 0L
internal actual fun normalizedFilename(name: String) = NSString.create(string = name).precomposedStringWithCanonicalMapping
internal actual fun isAccessDenied(e: Exception) = false

internal actual suspend fun TransferFile.appendVerified(offset: Long, write: suspend (BufferedSink) -> Unit) {
    require(fs.metadataOrNull(path)?.symlinkTarget == null)
    fs.openReadWrite(path).use { handle ->
        require(handle.size() == offset)
        try { handle.sink(offset).buffer().use { write(it) } } finally { handle.flush() }
    }
}

internal actual suspend fun hashFile(file: TransferFile): ByteArray {
    val digest = TransferDigest()
    fs.source(file.path).buffer().use { source ->
        val bytes = ByteArray(65536)
        while (true) {
            currentCoroutineContext().ensureActive()
            val n = source.read(bytes)
            if (n < 0) break
            digest.update(bytes, 0, n)
        }
    }
    return digest.digest()
}

internal actual class TransferJournal actual constructor(directory: TransferFile) {
    private val dir = directory.path
    private val board = dir / "queue.json"
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }
    init { fs.createDirectories(dir) }
    actual fun load(): TransferBoard {
        if (!fs.exists(board)) return TransferBoard()
        return try {
            json.decodeFromString<TransferBoard>(fs.read(board) { readUtf8() })
        } catch (_: kotlinx.serialization.SerializationException) {
            fs.atomicMove(board, dir / "corrupt-${Uuid.random()}.json")
            TransferBoard()
        }
    }
    actual fun persist(value: TransferBoard) {
        val temp = dir / "queue.tmp"
        fs.openReadWrite(temp).use { handle ->
            handle.resize(0)
            handle.sink().buffer().use { it.writeUtf8(json.encodeToString(value)) }
            handle.flush()
        }
        fs.atomicMove(temp, board)
    }
    actual fun receipt(task: FileTask): TransferFile {
        require(Uuid.parse(task.localKey).toString() == task.localKey)
        return TransferFile(dir / "${task.localKey}.receipt")
    }
}

internal actual class Receipt actual constructor(file: TransferFile) : AutoCloseable {
    private val handle = fs.openReadWrite(file.path)
    private val folders = mutableMapOf<Int, String>()
    private var completed = 0
    actual val count get() = completed
    init {
        try {
            handle.source().buffer().use { input ->
                var position = 0L
                while (!input.exhausted()) {
                    if (!input.request(5)) break
                    val folder = input.readByte().toInt() == 1
                    val length = input.readInt()
                    require(length in 1..65535 && completed < MAX_ENTRIES)
                    if (!input.request(length.toLong())) break
                    val saved = input.readUtf8(length.toLong())
                    if (folder) folders[completed] = saved
                    completed++
                    position += 5 + length
                }
                if (position != handle.size()) handle.resize(position)
            }
        } catch (e: Exception) { handle.close(); throw e }
    }
    actual fun parent(root: String, index: Int) = if (index < 0) root else folders.getValue(index)
    actual fun commit(folder: Boolean, path: String) {
        val bytes = path.encodeToByteArray()
        require(bytes.size in 1..65535)
        handle.sink(handle.size()).buffer().use { it.writeByte(if (folder) 1 else 0).writeInt(bytes.size).write(bytes) }
        handle.flush()
        if (folder) folders[completed] = path
        completed++
    }
    actual override fun close() = handle.close()
}

internal fun transferRoot(): Path = NSHomeDirectory().toPath() / "Library" / "Application Support" / "AnkiDeskFiles"

/** All refs are relative: an iOS update may change the absolute sandbox path. */
internal class AppleStorage(
    private val directory: Path,
    private val capacity: () -> Long = { iosMedia.freeBytes() },
) : TransferStorage {
    private val inbox = directory / "Inbox"
    init { fs.createDirectories(inbox) }
    private fun resolve(base: Path, ref: String): Path {
        var path = base
        if (ref.isNotEmpty()) for (part in ref.split('/')) {
            require(validComponent(part))
            path /= part
            require(fs.metadata(path).symlinkTarget == null)
        }
        return path
    }
    private fun source(ref: String): Path = resolve(directory / "Outbox", ref)
    override fun releaseSources(refs: List<String>) {
        for (ref in refs) {
            val id = ref.substringBefore('/')
            if (id.matches(Regex("[a-fA-F0-9-]{36}"))) runCatching { fs.deleteRecursively(directory / "Outbox" / id) }
        }
    }
    override fun item(ref: String): LocalItem {
        val path = source(ref)
        val meta = fs.metadata(path)
        require(meta.isRegularFile || meta.isDirectory)
        return LocalItem(ref, path.name, meta.isDirectory, if (meta.isDirectory) 0L else requireNotNull(meta.size), meta.lastModifiedAtMillis ?: 0)
    }
    override fun children(ref: String) = fs.list(source(ref)).take(MAX_ENTRIES + 1).map { item("$ref/${it.name}") }
    override fun read(ref: String): TransferInput = object : TransferInput(source(ref)) {}
    override fun folderLabel(ref: String) = "AnkiDesk / Inbox"
    override fun available(ref: String) = capacity()
    override fun mobile() = iosMedia.metered()
    override fun stage(root: String, key: String): TransferFile {
        require(root == "Inbox" && key.matches(Regex("[a-f0-9-]+")))
        return TransferFile(directory / "$key.partial")
    }
    private fun create(root: String, parent: String, name: String, publish: (Path) -> Unit): String {
        require(root == "Inbox" && (parent == root || parent.startsWith("$root/")))
        val dir = resolve(directory, parent)
        require(fs.metadata(dir).isDirectory)
        for (n in 0..MAX_ENTRIES) {
            val path = dir / uniqueName(name, n)
            if (fs.metadataOrNull(path) == null) {
                publish(path)
                return path.relativeTo(directory).toString()
            }
        }
        throw IOException("Too many collisions")
    }
    override fun createFolder(root: String, parent: String, name: String) = create(root, parent, name) { fs.createDirectory(it, true) }
    override suspend fun publish(root: String, parent: String, name: String, stage: TransferFile, digest: ByteArray): String =
        create(root, parent, name) { target ->
            require(stage.path.parent == directory && fs.metadata(stage.path).isRegularFile)
            if (!NSFileManager.defaultManager.moveItemAtPath(stage.path.toString(), target.toString(), null)) throw IOException("Cannot publish file")
        }
}
