package io.github.ankidesk.crypto

/** String operations of the CPace specification. */
object CpaceEncoding {
    /** Returns [data] preceded by its length in LEB128 encoding. */
    fun prependLen(data: ByteArray): ByteArray {
        val prefix = ByteArray(5)
        var count = 0
        var n = data.size
        do {
            var b = n and 0x7f
            n = n ushr 7
            if (n != 0) b = b or 0x80
            prefix[count++] = b.toByte()
        } while (n != 0)
        return prefix.copyOf(count) + data
    }

    /** Concatenates the parts, each preceded by its length. */
    fun lvCat(vararg parts: ByteArray): ByteArray = parts.fold(ByteArray(0)) { acc, part -> acc + prependLen(part) }

    /** Hash input for the generator. The zero padding makes the password fill the first hash block on its own. */
    fun generatorString(dsi: ByteArray, prs: ByteArray, ci: ByteArray, sid: ByteArray, hashBlockSize: Int): ByteArray {
        val padding = maxOf(0, hashBlockSize - 1 - prependLen(prs).size - prependLen(dsi).size)
        return lvCat(dsi, prs, ByteArray(padding), ci, sid)
    }
}
