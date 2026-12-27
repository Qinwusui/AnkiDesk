package io.github.ankidesk.ui.app

import okio.BufferedSink
import okio.buffer
import okio.source
import okio.sink
import java.nio.channels.Channels
import java.nio.channels.FileChannel
import java.nio.file.StandardOpenOption
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.serialization.json.Json
import java.io.File
import java.io.FileOutputStream
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.util.UUID
import java.text.Normalizer

internal actual suspend fun hashFile(file: TransferFile): ByteArray {
    val digest = MessageDigest.getInstance("SHA-256")
    val bytes = ByteArray(128 * 1024)
    file.inputStream().use { input ->
        while (true) {
            currentCoroutineContext().ensureActive()
            val read = input.read(bytes)
            if (read < 0) break
            digest.update(bytes, 0, read)
        }
    }
    return digest.digest()
}

/** All state lives under a server + account + device namespace, never under a peer-supplied name. */
internal actual class TransferJournal actual constructor(val directory: TransferFile) {
    private val board = directory.resolve("queue.json")
    private val json =
        Json {
            ignoreUnknownKeys = true
            encodeDefaults = true
        }

    init {
        check(directory.isDirectory || directory.mkdirs())
        require(!Files.isSymbolicLink(directory.toPath()))
        if (directory
                .toPath()
                .fileSystem
                .supportedFileAttributeViews()
                .contains("posix")
        ) {
            Files.setPosixFilePermissions(
                directory.toPath(),
                java.nio.file.attribute.PosixFilePermissions
                    .fromString("rwx------"),
            )
        }
    }

    actual fun load(): TransferBoard {
        if (!board.isFile) return TransferBoard()
        return try {
            json.decodeFromString<TransferBoard>(board.readText())
        } catch (_: kotlinx.serialization.SerializationException) {
            // Do not trust partial records, or silently overwrite the only copy of the previous queue.
            Files.move(board.toPath(), directory.resolve("corrupt-${UUID.randomUUID()}.json").toPath())
            TransferBoard()
        }
    }

    actual fun persist(value: TransferBoard) {
        val temp = directory.resolve("queue.tmp")
        FileOutputStream(temp).use {
            it.write(json.encodeToString(value).toByteArray())
            it.fd.sync()
        }
        Files.move(temp.toPath(), board.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE)
    }

    actual fun receipt(task: FileTask): TransferFile {
        require(UUID.fromString(task.localKey).toString() == task.localKey)
        return directory.resolve("${task.localKey}.receipt")
    }
}

/** Append only after publishing an entry. A partially written trailing record can be replayed. */
internal actual class Receipt actual constructor(file: TransferFile) : AutoCloseable {
    private val stream = java.io.RandomAccessFile(file, "rw")
    private val folders = mutableMapOf<Int, String>()
    private var completed = 0
    actual val count get() = completed
    var lastSaved = ""
        private set

    init {
        while (stream.filePointer < stream.length()) {
            val position = stream.filePointer
            try {
                val folder = stream.readBoolean()
                val path = stream.readUTF()
                if (folder) folders[completed] = path
                lastSaved = path
                completed++
                require(completed <= MAX_ENTRIES)
            } catch (_: java.io.EOFException) {
                stream.setLength(position)
                break
            }
        }
    }

    actual fun parent(root: String, index: Int): String = if (index < 0) root else folders.getValue(index)

    actual fun commit(folder: Boolean, path: String) {
        stream.writeBoolean(folder)
        stream.writeUTF(path)
        stream.fd.sync()
        if (folder) folders[completed] = path
        lastSaved = path
        completed++
    }

    actual override fun close() = stream.close()
}

internal actual typealias TransferFile = File
internal actual typealias TransferInput = InputStream
internal actual fun isAccessDenied(e: Exception) = e is SecurityException
internal actual fun normalizedFilename(name: String): String = Normalizer.normalize(name, Normalizer.Form.NFC)
internal actual fun TransferInput.asBufferedSource() = source().buffer()
internal actual fun TransferFile.byteCount() = length()
internal actual fun TransferFile.present() = exists()
internal actual fun TransferFile.discard() { delete() }
internal actual suspend fun TransferFile.appendVerified(offset: Long, write: suspend (BufferedSink) -> Unit) {
    require(!Files.isSymbolicLink(toPath()))
    FileChannel.open(toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS).use { file ->
        require(file.size() == offset)
        file.position(offset)
        val out = Channels.newOutputStream(file).sink().buffer()
        try { write(out) } finally { out.flush(); file.force(true) }
    }
}
