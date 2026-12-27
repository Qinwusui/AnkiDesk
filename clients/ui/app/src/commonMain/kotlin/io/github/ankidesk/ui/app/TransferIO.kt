package io.github.ankidesk.ui.app

import okio.Buffer
import okio.BufferedSink
import okio.BufferedSource
import okio.HashingSink
import okio.blackholeSink

internal expect open class TransferFile
internal expect abstract class TransferInput
internal expect fun TransferInput.asBufferedSource(): BufferedSource
internal expect fun TransferFile.present(): Boolean
internal expect fun TransferFile.byteCount(): Long
internal expect fun TransferFile.discard()
internal expect suspend fun TransferFile.appendVerified(offset: Long, write: suspend (BufferedSink) -> Unit)
internal expect suspend fun hashFile(file: TransferFile): ByteArray
internal expect fun normalizedFilename(name: String): String
internal expect fun isAccessDenied(e: Exception): Boolean

internal expect class TransferJournal(directory: TransferFile) {
    fun load(): TransferBoard
    fun persist(value: TransferBoard)
    fun receipt(task: FileTask): TransferFile
}

internal expect class Receipt(file: TransferFile) : AutoCloseable {
    val count: Int
    fun parent(root: String, index: Int): String
    fun commit(folder: Boolean, path: String)
    override fun close()
}

internal class TransferDigest {
    private val hash = HashingSink.sha256(blackholeSink())
    fun update(bytes: ByteArray, offset: Int = 0, count: Int = bytes.size) {
        hash.write(Buffer().write(bytes, offset, count), count.toLong())
    }
    fun digest(bytes: ByteArray? = null): ByteArray {
        if (bytes != null) update(bytes)
        return hash.hash.toByteArray()
    }
}

internal fun sameDigest(a: ByteArray, b: ByteArray) = a.contentEquals(b)
internal fun Buffer.readUnsignedByte() = readByte().toInt() and 255
internal fun Buffer.available() = size.toInt()
internal fun Buffer.writeBoolean(value: Boolean) { writeByte(if (value) 1 else 0) }
internal fun Buffer.readBoolean() = readUnsignedByte().also { require(it < 2) } != 0

// Android's DataOutputStream.writeUTF encodes UTF-16 code units separately (including surrogate pairs).
internal fun Buffer.writeUTF(value: String) {
    val data = Buffer()
    for (c in value) {
        val n = c.code
        when (n) {
            in 1..127 -> data.writeByte(n)
            in 0..2047 -> data.writeByte(192 or (n shr 6)).writeByte(128 or (n and 63))
            else -> data.writeByte(224 or (n shr 12)).writeByte(128 or ((n shr 6) and 63)).writeByte(128 or (n and 63))
        }
    }
    require(data.size <= 65535)
    writeShort(data.size.toInt())
    writeAll(data)
}

internal fun Buffer.readUTF(): String {
    val length = readShort().toInt() and 65535
    val data = Buffer().apply { write(this@readUTF, length.toLong()) }
    fun continuation() = data.readUnsignedByte().also { require(it in 128..191) } and 63
    return buildString {
        while (!data.exhausted()) {
            val c = data.readUnsignedByte()
            val n = when (c) {
                in 1..127 -> c
                in 192..223 -> (((c and 31) shl 6) or continuation()).also { require(it == 0 || it >= 128) }
                in 224..239 -> (((c and 15) shl 12) or (continuation() shl 6) or continuation()).also { require(it >= 2048) }
                else -> error("Invalid modified UTF-8")
            }
            append(n.toChar())
        }
    }.also { it.encodeToByteArray(throwOnInvalidSequence = true) }
}
