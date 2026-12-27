package io.github.ankidesk.crypto

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNotEquals
import kotlin.test.assertTrue

class CpaceTest {
    private fun hex(s: String): ByteArray {
        require(s.length % 2 == 0)
        return ByteArray(s.length / 2) { s.substring(2 * it, 2 * it + 2).toInt(16).toByte() }
    }

    private fun ByteArray.toHex(): String = joinToString("") { (it.toInt() and 0xff).toString(16).padStart(2, '0') }

    private val prs = hex(CpaceVectors.PRS)
    private val ci = hex(CpaceVectors.CI)
    private val sid = hex(CpaceVectors.SID)
    private val adA = hex(CpaceVectors.AD_A)
    private val adB = hex(CpaceVectors.AD_B)

    private fun partyA() = CpaceExchange.startWithScalar(hex(CpaceVectors.SCALAR_A), prs, ci, sid)

    private fun partyB() = CpaceExchange.startWithScalar(hex(CpaceVectors.SCALAR_B), prs, ci, sid)

    @Test
    fun prependLenUsesLeb128() {
        assertEquals("00", CpaceEncoding.prependLen(ByteArray(0)).toHex())
        assertEquals("0431323334", CpaceEncoding.prependLen("1234".encodeToByteArray()).toHex())
        assertEquals("7f" + "00".repeat(127), CpaceEncoding.prependLen(ByteArray(127)).toHex())
        assertEquals("8001" + "00".repeat(128), CpaceEncoding.prependLen(ByteArray(128)).toHex())
    }

    @Test
    fun lvCatPrefixesEveryPart() {
        val parts = arrayOf("1234", "5", "", "678").map { it.encodeToByteArray() }.toTypedArray()
        assertEquals("043132333401350003363738", CpaceEncoding.lvCat(*parts).toHex())
    }

    @Test
    fun generatorMatchesVector() {
        assertEquals(CpaceVectors.GENERATOR, CpaceExchange.calculateGenerator(prs, ci, sid).toHex())
    }

    @Test
    fun sharesMatchVector() {
        assertEquals(CpaceVectors.SHARE_A, partyA().share.toHex())
        assertEquals(CpaceVectors.SHARE_B, partyB().share.toHex())
    }

    @Test
    fun sharedPointMatchesVector() {
        val k = Curve25519.x25519(hex(CpaceVectors.SCALAR_A), hex(CpaceVectors.SHARE_B))
        assertEquals(CpaceVectors.K, k.toHex())
    }

    @Test
    fun bothPartiesDeriveTheVectorKey() {
        val a = partyA()
        val b = partyB()
        assertEquals(CpaceVectors.ISK_IR, a.finish(CpaceRole.Initiator, adA, b.share, adB).toHex())
        assertEquals(CpaceVectors.ISK_IR, b.finish(CpaceRole.Responder, adB, a.share, adA).toHex())
    }

    @Test
    fun lowOrderSharesAreRejected() {
        assertTrue(CpaceVectors.INVALID_SHARES.isNotEmpty())
        for (share in CpaceVectors.INVALID_SHARES) {
            assertFailsWith<InvalidPeerShareException>("share $share") {
                partyA().finish(CpaceRole.Initiator, adA, hex(share), adB)
            }
        }
    }

    @Test
    fun wrongLengthShareIsRejected() {
        val share = hex(CpaceVectors.SHARE_B)
        for (bad in listOf(ByteArray(0), share.copyOf(31), share + 0)) {
            assertFailsWith<InvalidPeerShareException>("${bad.size} bytes") {
                partyA().finish(CpaceRole.Initiator, adA, bad, adB)
            }
        }
    }

    @Test
    fun samePasswordGivesSameKeyWithFreshRandomness() {
        val a = CpaceExchange.start("secret".encodeToByteArray(), ci, sid)
        val b = CpaceExchange.start("secret".encodeToByteArray(), ci, sid)
        assertNotEquals(a.share.toHex(), b.share.toHex())
        val keyA = a.finish(CpaceRole.Initiator, adA, b.share, adB)
        val keyB = b.finish(CpaceRole.Responder, adB, a.share, adA)
        assertEquals(CpaceExchange.KEY_SIZE, keyA.size)
        assertEquals(keyA.toHex(), keyB.toHex())
    }

    @Test
    fun differentPasswordsGiveDifferentKeys() {
        val a = CpaceExchange.start("secret".encodeToByteArray(), ci, sid)
        val b = CpaceExchange.start("Secret".encodeToByteArray(), ci, sid)
        val keyA = a.finish(CpaceRole.Initiator, adA, b.share, adB)
        val keyB = b.finish(CpaceRole.Responder, adB, a.share, adA)
        assertNotEquals(keyA.toHex(), keyB.toHex())
    }

    @Test
    fun sharesWithTopBitSetGiveTheVectorResults() {
        // Bit 255 of a share is ignored, so these are ordinary points and not low-order ones.
        val scalar = hex(CpaceVectors.LOW_ORDER_SCALAR)
        assertTrue(CpaceVectors.NON_CANONICAL.isNotEmpty())
        for ((u, q) in CpaceVectors.NON_CANONICAL) {
            assertEquals(q, Curve25519.x25519(scalar, hex(u)).toHex(), "point $u")
        }
        for (share in CpaceVectors.INVALID_SHARES) {
            assertTrue(Curve25519.isAllZero(Curve25519.x25519(scalar, hex(share))), "point $share")
        }
    }
}
