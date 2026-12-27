package io.github.ankidesk.ui.app

import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

internal const val MAX_ENTRIES = 100_000
internal const val RESERVE_BYTES = 2L * GIB
private const val MAX_NAMES = 32 * 1024 * 1024
private const val MAX_DEPTH = 64
private val reserved = Regex("(?i)(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\..*)?")

internal fun validComponent(value: String): Boolean =
    value.isNotBlank() && value !in setOf(".", "..") && value.last() !in ". " && value.encodeToByteArray().size <= 240 &&
        value.none { it.isISOControl() || it in "/\\:*?\"<>|" } && !reserved.matches(value)

internal fun uniqueName(name: String, ordinal: Int): String {
    require(validComponent(name))
    if (ordinal == 0) return name
    val split = name.lastIndexOf('.').takeIf { it > 0 && name.length - it < 32 } ?: name.length
    var base = name.take(split)
    val suffix = " ($ordinal)" + name.substring(split)
    while ((base + suffix).encodeToByteArray().size > 240) base = base.dropLast(1)
    return base.trimEnd { it.isHighSurrogate() } + suffix
}

internal data class LocalItem(val ref: String, val name: String, val folder: Boolean, val size: Long, val modified: Long)

internal data class FileEntry(val item: LocalItem, val parent: Int)

internal data class FileManifest(val entries: List<FileEntry>, val total: Long, val hash: String)

internal interface TransferStorage {
    fun item(ref: String): LocalItem

    fun children(ref: String): List<LocalItem>

    fun read(ref: String): TransferInput

    fun folderLabel(ref: String): String

    fun available(ref: String): Long

    fun createFolder(root: String, parent: String, name: String): String

    fun stage(root: String, key: String): TransferFile

    suspend fun publish(root: String, parent: String, name: String, stage: TransferFile, digest: ByteArray): String

    fun releaseSources(refs: List<String>) = Unit

    fun mobile(): Boolean = false

    fun background(task: FileTask?) = Unit
}

internal class ManifestBuilder {
    private val digest = TransferDigest()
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
        val baseKey = "$parent:" + source.name.lowercase()
        var index = suffixes[baseKey] ?: 0
        while (!names.add("$parent:" + normalizedFilename(name).lowercase())) {
            require(rename) { "Duplicate entry" }
            name = uniqueName(source.name, ++index)
        }
        if (index > 0) suffixes[baseKey] = index
        nameSize += name.encodeToByteArray().size
        require(nameSize <= MAX_NAMES)
        val entry = FileEntry(source.copy(name = name), parent)
        entries.add(entry)
        bytes = (bytes + source.size).also { require(it >= 0) }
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
