package io.github.ankidesk.crypto

import okio.ByteString.Companion.toByteString

/** A 32-byte Ed25519 seed and its derived 32-byte public key. */
class Ed25519KeyPair(seed: ByteArray, publicKey: ByteArray) {
    private val rawSeed = seed.copyOf()
    private val rawPublicKey = publicKey.copyOf()

    val seed: ByteArray get() = rawSeed.copyOf()
    val publicKey: ByteArray get() = rawPublicKey.copyOf()
}

/**
 * Pure-Kotlin RFC 8032 Ed25519 key generation, signing, and verification using TweetNaCl's
 * 16-limb GF(2^255 - 19) arithmetic.
 */
object Ed25519 {
    const val SEED_SIZE = 32
    const val PUBLIC_KEY_SIZE = 32
    const val SIGNATURE_SIZE = 64

    private val GF0 = LongArray(16)
    private val GF1 = LongArray(16).also { it[0] = 1 }
    private val D =
        gf(
            0x78a3,
            0x1359,
            0x4dca,
            0x75eb,
            0xd8ab,
            0x4141,
            0x0a4d,
            0x0070,
            0xe898,
            0x7779,
            0x4079,
            0x8cc7,
            0xfe73,
            0x2b6f,
            0x6cee,
            0x5203,
        )
    private val D2 =
        gf(
            0xf159,
            0x26b2,
            0x9b94,
            0xebd6,
            0xb156,
            0x8283,
            0x149a,
            0x00e0,
            0xd130,
            0xeef3,
            0x80f2,
            0x198e,
            0xfce7,
            0x56df,
            0xd9dc,
            0x2406,
        )
    private val X =
        gf(
            0xd51a,
            0x8f25,
            0x2d60,
            0xc956,
            0xa7b2,
            0x9525,
            0xc760,
            0x692c,
            0xdc5c,
            0xfdd6,
            0xe231,
            0xc0a4,
            0x53fe,
            0xcd6e,
            0x36d3,
            0x2169,
        )
    private val Y =
        gf(
            0x6658,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
            0x6666,
        )
    private val I =
        gf(
            0xa0b0,
            0x4a0e,
            0x1b27,
            0xc4ee,
            0xe478,
            0xad2f,
            0x1806,
            0x2f43,
            0xd7a7,
            0x3dfb,
            0x0099,
            0x2b4d,
            0xdf0b,
            0x4fc1,
            0x2480,
            0x2b83,
        )
    private val L =
        longArrayOf(
            0xed,
            0xd3,
            0xf5,
            0x5c,
            0x1a,
            0x63,
            0x12,
            0x58,
            0xd6,
            0x9c,
            0xf7,
            0xa2,
            0xde,
            0xf9,
            0xde,
            0x14,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x00,
            0x10,
        )

    fun generateKeyPair(): Ed25519KeyPair = keyPairFromSeed(secureRandomBytes(SEED_SIZE))

    fun keyPairFromSeed(seed: ByteArray): Ed25519KeyPair {
        require(seed.size == SEED_SIZE) { "Ed25519 seed must be $SEED_SIZE bytes" }
        val d = sha512(seed)
        clamp(d)
        val p = scalarBase(d)
        val pk = packPoint(p)
        d.fill(0)
        return Ed25519KeyPair(seed, pk)
    }

    fun sign(seed: ByteArray, message: ByteArray): ByteArray {
        require(seed.size == SEED_SIZE) { "Ed25519 seed must be $SEED_SIZE bytes" }
        val d = sha512(seed)
        clamp(d)
        val pk = packPoint(scalarBase(d))

        val rHash = sha512(d.copyOfRange(32, 64) + message)
        val r = modL(rHash)
        val rPoint = packPoint(scalarBase(r))

        val hram = modL(sha512(rPoint + pk + message))
        val sInput = LongArray(64)
        for (i in 0 until 32) sInput[i] = r[i].toLong() and 0xff
        for (i in 0 until 32) {
            val hi = hram[i].toLong() and 0xff
            for (j in 0 until 32) {
                sInput[i + j] += hi * (d[j].toLong() and 0xff)
            }
        }
        val s = reduceModL(sInput)
        d.fill(0)
        return rPoint + s
    }

    fun verify(publicKey: ByteArray, message: ByteArray, signature: ByteArray): Boolean {
        val sCheck = if (signature.size == SIGNATURE_SIZE) signature.copyOfRange(32, 64) else null
        val q =
            if (publicKey.size == PUBLIC_KEY_SIZE && sCheck != null && isCanonicalScalar(sCheck)) {
                unpackNeg(publicKey)
            } else {
                null
            }
        if (q == null || sCheck == null) return false
        val rBytes = signature.copyOfRange(0, 32)
        val h = modL(sha512(rBytes + publicKey + message))

        val p = Array(4) { LongArray(16) }
        val t = Array(4) { LongArray(16) }
        scalarMult(p, q, h)
        scalarMult(t, basePoint(), sCheck)
        addPoints(p, t)
        val computedR = packPoint(p)
        var diff = 0
        for (i in 0 until 32) diff = diff or ((computedR[i].toInt() xor rBytes[i].toInt()) and 0xff)
        return diff == 0
    }

    private fun clamp(d: ByteArray) {
        d[0] = (d[0].toInt() and 248).toByte()
        d[31] = ((d[31].toInt() and 127) or 64).toByte()
    }

    private fun isCanonicalScalar(s: ByteArray): Boolean {
        var cmp = 0
        for (i in 31 downTo 0) {
            val sb = s[i].toLong() and 0xff
            val lb = L[i]
            if (cmp == 0 && sb != lb) {
                cmp = if (sb < lb) -1 else 1
            }
        }
        return cmp < 0
    }

    private fun basePoint(): Array<LongArray> {
        val p = Array(4) { LongArray(16) }
        X.copyInto(p[0])
        Y.copyInto(p[1])
        GF1.copyInto(p[2])
        mul(p[3], X, Y)
        return p
    }

    private fun scalarBase(s: ByteArray): Array<LongArray> {
        val p = Array(4) { LongArray(16) }
        scalarMult(p, basePoint(), s)
        return p
    }

    private fun scalarMult(p: Array<LongArray>, q: Array<LongArray>, s: ByteArray) {
        val qCopy = Array(4) { q[it].copyOf() }
        GF0.copyInto(p[0])
        GF1.copyInto(p[1])
        GF1.copyInto(p[2])
        GF0.copyInto(p[3])
        for (i in 255 downTo 0) {
            val b = (s[i ushr 3].toInt() ushr (i and 7)) and 1
            cswap(p, qCopy, b)
            addPoints(qCopy, p)
            addPoints(p, p)
            cswap(p, qCopy, b)
        }
    }

    private fun addPoints(p: Array<LongArray>, q: Array<LongArray>) {
        val a = LongArray(16)
        val b = LongArray(16)
        val c = LongArray(16)
        val d = LongArray(16)
        val e = LongArray(16)
        val f = LongArray(16)
        val g = LongArray(16)
        val h = LongArray(16)
        val t = LongArray(16)

        sub(a, p[1], p[0])
        sub(t, q[1], q[0])
        mul(a, a, t)
        add(b, p[0], p[1])
        add(t, q[0], q[1])
        mul(b, b, t)
        mul(c, p[3], q[3])
        mul(c, c, D2)
        mul(d, p[2], q[2])
        add(d, d, d)
        sub(e, b, a)
        sub(f, d, c)
        add(g, d, c)
        add(h, b, a)

        mul(p[0], e, f)
        mul(p[1], h, g)
        mul(p[2], g, f)
        mul(p[3], e, h)
    }

    private fun cswap(p: Array<LongArray>, q: Array<LongArray>, b: Int) {
        val mask = -b.toLong()
        for (k in 0 until 4) {
            for (i in 0 until 16) {
                val t = mask and (p[k][i] xor q[k][i])
                p[k][i] = p[k][i] xor t
                q[k][i] = q[k][i] xor t
            }
        }
    }

    private fun packPoint(p: Array<LongArray>): ByteArray {
        val tx = LongArray(16)
        val ty = LongArray(16)
        val zi = LongArray(16)
        inv25519(zi, p[2])
        mul(tx, p[0], zi)
        mul(ty, p[1], zi)
        val r = pack25519(ty)
        r[31] = (r[31].toInt() xor (parity25519(tx) shl 7)).toByte()
        return r
    }

    private fun unpackNeg(p: ByteArray): Array<LongArray>? {
        val r = Array(4) { LongArray(16) }
        val t = LongArray(16)
        val chk = LongArray(16)
        val num = LongArray(16)
        val den = LongArray(16)
        val den2 = LongArray(16)
        val den4 = LongArray(16)
        val den6 = LongArray(16)

        GF1.copyInto(r[2])
        unpack25519(r[1], p)
        mul(num, r[1], r[1])
        mul(den, num, D)
        sub(num, num, r[2])
        add(den, r[2], den)

        mul(den2, den, den)
        mul(den4, den2, den2)
        mul(den6, den4, den2)
        mul(t, den6, den)
        mul(t, t, num)
        pow2523(t, t)
        mul(t, t, num)
        mul(t, t, den)
        mul(t, t, den)
        mul(r[0], t, den)

        mul(chk, r[0], r[0])
        mul(chk, chk, den)
        if (neq25519(chk, num) != 0) mul(r[0], r[0], I)
        mul(chk, r[0], r[0])
        mul(chk, chk, den)
        if (neq25519(chk, num) != 0) return null
        if (parity25519(r[0]) == ((p[31].toInt() ushr 7) and 1)) sub(r[0], GF0, r[0])
        mul(r[3], r[0], r[1])
        return r
    }

    private fun modL(r: ByteArray): ByteArray {
        val x = LongArray(64)
        for (i in r.indices) x[i] = r[i].toLong() and 0xff
        return reduceModL(x)
    }

    private fun reduceModL(x: LongArray): ByteArray {
        for (i in 63 downTo 32) {
            var carry = 0L
            for (j in i - 32 until i - 12) {
                x[j] += carry - 16L * x[i] * L[j - (i - 32)]
                carry = (x[j] + 128) shr 8
                x[j] -= carry shl 8
            }
            x[i - 12] += carry
            x[i] = 0
        }
        var carry = 0L
        for (j in 0 until 32) {
            x[j] += carry - (x[31] shr 4) * L[j]
            carry = x[j] shr 8
            x[j] = x[j] and 255
        }
        for (j in 0 until 32) x[j] -= carry * L[j]
        for (i in 0 until 32) {
            x[i + 1] += x[i] shr 8
            x[i] = x[i] and 255
        }
        return ByteArray(32) { x[it].toByte() }
    }

    private fun gf(vararg low: Long): LongArray = LongArray(16).also { low.copyInto(it) }

    private fun unpack25519(o: LongArray, n: ByteArray) {
        for (i in 0 until 16) {
            o[i] = (n[2 * i].toLong() and 0xff) or ((n[2 * i + 1].toLong() and 0xff) shl 8)
        }
        o[15] = o[15] and 0x7fff
    }

    private fun pack25519(n: LongArray): ByteArray {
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
        return ByteArray(32).also { o ->
            for (i in 0 until 16) {
                o[2 * i] = (t[i] and 0xff).toByte()
                o[2 * i + 1] = (t[i] shr 8).toByte()
            }
        }
    }

    private fun neq25519(a: LongArray, b: LongArray): Int {
        val c = pack25519(a)
        val d = pack25519(b)
        var diff = 0
        for (i in 0 until 32) diff = diff or ((c[i].toInt() xor d[i].toInt()) and 0xff)
        return if (diff == 0) 0 else 1
    }

    private fun parity25519(a: LongArray): Int = pack25519(a)[0].toInt() and 1

    private fun carry(o: LongArray) {
        for (i in 0 until 16) {
            o[i] += 1L shl 16
            val c = o[i] shr 16
            if (i < 15) o[i + 1] += c - 1 else o[0] += 38 * (c - 1)
            o[i] -= c shl 16
        }
    }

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

    private fun inv25519(o: LongArray, i: LongArray) {
        val c = i.copyOf()
        for (a in 253 downTo 0) {
            mul(c, c, c)
            if (a != 2 && a != 4) mul(c, c, i)
        }
        c.copyInto(o)
    }

    private fun pow2523(o: LongArray, i: LongArray) {
        val c = i.copyOf()
        for (a in 250 downTo 0) {
            mul(c, c, c)
            if (a != 1) mul(c, c, i)
        }
        c.copyInto(o)
    }

    private fun sha512(data: ByteArray): ByteArray = data.toByteString().sha512().toByteArray()
}
