package io.github.ankidesk.ui.app

import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.text.Normalizer
import java.util.Locale
import java.util.UUID

internal const val MAX_ENTRIES = 100_000
internal const val RESERVE_BYTES = 2L * GIB
private const val MAX_NAMES = 32 * 1024 * 1024
private const val MAX_DEPTH = 64
private val reserved = Regex("(?i)(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\..*)?")

internal fun validComponent(value: String): Boolean =
    value.isNotBlank() && value !in setOf(".", "..") && value.last() !in ". " && value.toByteArray().size <= 240 &&
        value.none { it.isISOControl() || it in "/\\:*?\"<>|" } && !reserved.matches(value)

internal fun uniqueName(name: String, ordinal: Int): String {
    require(validComponent(name))
    if (ordinal == 0) return name
    val split = name.lastIndexOf('.').takeIf { it > 0 && name.length - it < 32 } ?: name.length
    var base = name.take(split)
    val suffix = " ($ordinal)" + name.substring(split)
    while ((base + suffix).toByteArray().size > 240) base = base.dropLast(1)
    return base.trimEnd { it.isHighSurrogate() } + suffix
}

internal data class LocalItem(val ref: String, val name: String, val folder: Boolean, val size: Long, val modified: Long)

internal data class FileEntry(val item: LocalItem, val parent: Int)

internal data class FileManifest(val entries: List<FileEntry>, val total: Long, val hash: String)

internal interface TransferStorage {
    fun item(ref: String): LocalItem

    fun children(ref: String): List<LocalItem>

    fun read(ref: String): InputStream

    fun folderLabel(ref: String): String

    fun available(ref: String): Long

    fun createFolder(root: String, parent: String, name: String): String

    fun stage(root: String, key: String): File

    suspend fun publish(root: String, parent: String, name: String, stage: File, digest: ByteArray): String

    fun mobile(): Boolean = false

    fun background(task: FileTask?) = Unit
}

internal class ManifestBuilder {
    private val digest = MessageDigest.getInstance("SHA-256")
    private val entries = mutableListOf<FileEntry>()
    private var bytes = 0L
    private var nameSize = 0
    private val depths = mutableListOf<Int>()
    private val names = hashSetOf<String>()
    private val suffixes = mutableMapOf<String, Int>()

    fun append(parent: Int, source: LocalItem, rename: Boolean) {
        require(entries.size < MAX_ENTRIES && parent >= -1 && parent < entries.size && (parent < 0 || entries[parent].item.folder))
        val depth = if (parent < 0) 1 else depths[parent] + 1
        require(depth <= MAX_DEPTH && source.size >= 0 && (!source.folder || source.size == 0L))
        depths.add(depth)
        require(validComponent(source.name)) { "Unsafe file name" }
        var name = source.name
        val baseKey = "$parent:" + source.name.lowercase(Locale.ROOT)
        var index = suffixes[baseKey] ?: 0
        while (!names.add("$parent:" + Normalizer.normalize(name, Normalizer.Form.NFC).lowercase(Locale.ROOT))) {
            require(rename) { "Duplicate entry" }
            name = uniqueName(source.name, ++index)
        }
        if (index > 0) suffixes[baseKey] = index
        nameSize += name.toByteArray().size
        require(nameSize <= MAX_NAMES)
        val entry = FileEntry(source.copy(name = name), parent)
        entries.add(entry)
        bytes = Math.addExact(bytes, source.size)
        digest.update(entry.metadata())
    }

    fun finish(): FileManifest {
        require(entries.isNotEmpty())
        return FileManifest(entries, bytes, digest.digest().hex())
    }
}

internal fun ByteArray.hex(): String = joinToString("") { (it.toInt() and 255).toString(16).padStart(2, '0') }

internal suspend fun indexSources(storage: TransferStorage, sources: List<String>): FileManifest {
    val builder = ManifestBuilder()
    val visited = hashSetOf<String>()
    var count = 0

    suspend fun visit(item: LocalItem, parent: Int) {
        currentCoroutineContext().ensureActive()
        val position = count++
        builder.append(parent, item, true)
        if (item.folder) {
            require(visited.add(item.ref)) { "Recursive folder" }
            storage.children(item.ref).sortedWith(compareBy({ it.name }, { it.ref })).forEach { visit(it, position) }
        }
    }
    sources.distinct().forEach { visit(storage.item(it), -1) }
    return builder.finish()
}

internal suspend fun hashFile(file: File): ByteArray {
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
internal class TransferJournal(val directory: File) {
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

    fun load(): TransferBoard {
        if (!board.isFile) return TransferBoard()
        return try {
            json.decodeFromString<TransferBoard>(board.readText())
        } catch (_: kotlinx.serialization.SerializationException) {
            // Do not trust partial records, or silently overwrite the only copy of the previous queue.
            Files.move(board.toPath(), directory.resolve("corrupt-${UUID.randomUUID()}.json").toPath())
            TransferBoard()
        }
    }

    fun persist(value: TransferBoard) {
        val temp = directory.resolve("queue.tmp")
        FileOutputStream(temp).use {
            it.write(json.encodeToString(value).toByteArray())
            it.fd.sync()
        }
        Files.move(temp.toPath(), board.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE)
    }

    fun receipt(task: FileTask): File {
        require(UUID.fromString(task.localKey).toString() == task.localKey)
        return directory.resolve("${task.localKey}.receipt")
    }
}

/** Append only after publishing an entry. A partially written trailing record can be replayed. */
internal class Receipt(file: File) : AutoCloseable {
    private val stream = java.io.RandomAccessFile(file, "rw")
    private val folders = mutableMapOf<Int, String>()
    var count = 0
        private set
    var lastSaved = ""
        private set

    init {
        while (stream.filePointer < stream.length()) {
            val position = stream.filePointer
            try {
                val folder = stream.readBoolean()
                val path = stream.readUTF()
                if (folder) folders[count] = path
                lastSaved = path
                count++
                require(count <= MAX_ENTRIES)
            } catch (_: java.io.EOFException) {
                stream.setLength(position)
                break
            }
        }
    }

    fun parent(root: String, index: Int): String = if (index < 0) root else folders.getValue(index)

    fun commit(folder: Boolean, path: String) {
        stream.writeBoolean(folder)
        stream.writeUTF(path)
        stream.fd.sync()
        if (folder) folders[count] = path
        lastSaved = path
        count++
    }

    override fun close() = stream.close()
}
