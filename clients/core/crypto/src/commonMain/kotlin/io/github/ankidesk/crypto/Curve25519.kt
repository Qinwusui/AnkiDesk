package io.github.ankidesk.crypto

/**
 * Arithmetic on Curve25519 in Montgomery form: the X25519 function of RFC 7748 and the
 * Elligator 2 map of RFC 9380.
 *
 * Field elements are 16 limbs of 16 bits, after TweetNaCl. No branch or memory access
 * depends on a secret value.
 */
internal object Curve25519 {
    const val SIZE = 32

    private val A24 = limbs(0xDB41, 1) // 121665
    private val CURVE_A = limbs(0x6D06, 7) // 486662

    private fun limbs(vararg low: Long): LongArray = LongArray(16).also { low.copyInto(it) }

    /** X25519(scalar, u). Returns 32 zero bytes when u is a low-order point. */
    fun x25519(scalar: ByteArray, u: ByteArray): ByteArray {
        require(scalar.size == SIZE && u.size == SIZE) { "X25519 inputs must be 32 bytes" }
        val z = scalar.copyOf()
        z[31] = ((z[31].toInt() and 127) or 64).toByte()
        z[0] = (z[0].toInt() and 248).toByte()

        val x = unpack(u)
        val a = LongArray(16)
        val b = x.copyOf()
        val c = LongArray(16)
        val d = LongArray(16)
        val e = LongArray(16)
        val f = LongArray(16)
        a[0] = 1
        d[0] = 1
        for (i in 254 downTo 0) {
            val bit = (z[i ushr 3].toInt() ushr (i and 7)) and 1
            swap(a, b, bit)
            swap(c, d, bit)
            add(e, a, c)
            sub(a, a, c)
            add(c, b, d)
            sub(b, b, d)
            mul(d, e, e)
            mul(f, a, a)
            mul(a, c, a)
            mul(c, b, e)
            add(e, a, c)
            sub(a, a, c)
            mul(b, a, a)
            sub(c, d, f)
            mul(a, c, A24)
            add(a, a, d)
            mul(c, c, a)
            mul(a, d, f)
            mul(d, b, x)
            mul(b, e, e)
            swap(a, b, bit)
            swap(c, d, bit)
        }
        invert(c, c)
        mul(a, a, c)
        z.fill(0)
        return pack(a)
    }

    /**
     * Maps 32 bytes, read as a field element with the top bit ignored, to the u-coordinate
     * of a point on the curve. Uses the non-square Z = 2.
     */
    fun elligator2(input: ByteArray): ByteArray {
        require(input.size == SIZE) { "Elligator 2 input must be 32 bytes" }
        val r = unpack(input)
        val zero = LongArray(16)
        val one = limbs(1)

        // v = -A / (1 + 2r^2). The denominator is never zero because 2 is not a square.
        val d = LongArray(16)
        mul(d, r, r)
        add(d, d, d)
        add(d, d, one)
        invert(d, d)
        val v = LongArray(16)
        mul(v, d, CURVE_A)
        sub(v, zero, v)

        // gx = v^3 + A*v^2 + v
        val v2 = LongArray(16)
        mul(v2, v, v)
        val gx = LongArray(16)
        mul(gx, v2, v)
        val t = LongArray(16)
        mul(t, v2, CURVE_A)
        add(gx, gx, t)
        add(gx, gx, v)

        // Legendre symbol: gx^((p-1)/2) = (gx^((p-5)/8))^4 * gx^2, which is 1 for a square.
        val symbol = LongArray(16)
        pow2523(symbol, gx)
        mul(symbol, symbol, symbol)
        mul(symbol, symbol, symbol)
        mul(t, gx, gx)
        mul(symbol, symbol, t)
        val isSquare = isOne(pack(symbol))

        // The result is v if gx is a square, and -v - A otherwise.
        val alt = LongArray(16)
        sub(alt, zero, v)
        sub(alt, alt, CURVE_A)
        swap(v, alt, 1 - isSquare)
        return pack(v)
    }

    fun isAllZero(bytes: ByteArray): Boolean {
        var acc = 0
        for (b in bytes) acc = acc or b.toInt()
        return acc == 0
    }

    private fun isOne(bytes: ByteArray): Int {
        var diff = (bytes[0].toInt() and 0xff) xor 1
        for (i in 1 until SIZE) diff = diff or (bytes[i].toInt() and 0xff)
        return (diff - 1) ushr 31
    }

    private fun unpack(n: ByteArray): LongArray {
        val o = LongArray(16)
        for (i in 0 until 16) {
            o[i] = (n[2 * i].toLong() and 0xff) or ((n[2 * i + 1].toLong() and 0xff) shl 8)
        }
        o[15] = o[15] and 0x7fff
        return o
    }

    /** Fully reduces the element and encodes it as 32 little-endian bytes. */
    private fun pack(n: LongArray): ByteArray {
        val t = n.copyOf()
        val m = LongArray(16)
        carry(t)
        carry(t)
        carry(t)
        repeat(2) {
            m[0] = t[0] - 0xffed
            for (i in 1 until 15) {
                m[i] = t[i] - 0xffff - ((m[i - 1] shr 16) and 1)
                m[i - 1] = m[i - 1] and 0xffff
            }
            m[15] = t[15] - 0x7fff - ((m[14] shr 16) and 1)
            val borrow = ((m[15] shr 16) and 1).toInt()
            m[14] = m[14] and 0xffff
            swap(t, m, 1 - borrow)
        }
        val o = ByteArray(SIZE)
        for (i in 0 until 16) {
            o[2 * i] = (t[i] and 0xff).toByte()
            o[2 * i + 1] = (t[i] shr 8).toByte()
        }
        return o
    }

    private fun carry(o: LongArray) {
        for (i in 0 until 16) {
            o[i] += 1L shl 16
            val c = o[i] shr 16
            if (i < 15) o[i + 1] += c - 1 else o[0] += 38 * (c - 1)
            o[i] -= c shl 16
        }
    }

    /** Swaps p and q when bit is 1 and leaves them alone when it is 0. */
    private fun swap(p: LongArray, q: LongArray, bit: Int) {
        val mask = -bit.toLong()
        for (i in 0 until 16) {
            val t = mask and (p[i] xor q[i])
            p[i] = p[i] xor t
            q[i] = q[i] xor t
        }
    }

    private fun add(o: LongArray, a: LongArray, b: LongArray) {
        for (i in 0 until 16) o[i] = a[i] + b[i]
    }

    private fun sub(o: LongArray, a: LongArray, b: LongArray) {
        for (i in 0 until 16) o[i] = a[i] - b[i]
    }

    private fun mul(o: LongArray, a: LongArray, b: LongArray) {
        val t = LongArray(31)
        for (i in 0 until 16) {
            val ai = a[i]
            for (j in 0 until 16) t[i + j] += ai * b[j]
        }
        for (i in 0 until 15) t[i] += 38 * t[i + 16]
        for (i in 0 until 16) o[i] = t[i]
        carry(o)
        carry(o)
    }

    /** o = i^(p-2), the inverse of i. */
    private fun invert(o: LongArray, i: LongArray) {
        val c = i.copyOf()
        for (a in 253 downTo 0) {
            mul(c, c, c)
            if (a != 2 && a != 4) mul(c, c, i)
        }
        c.copyInto(o)
    }

    /** o = i^((p-5)/8). */
    private fun pow2523(o: LongArray, i: LongArray) {
        val c = i.copyOf()
        for (a in 250 downTo 0) {
            mul(c, c, c)
            if (a != 1) mul(c, c, i)
        }
        c.copyInto(o)
    }
}
