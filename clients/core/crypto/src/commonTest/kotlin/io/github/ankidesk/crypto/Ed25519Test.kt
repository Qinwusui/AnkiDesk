package io.github.ankidesk.crypto

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class Ed25519Test {
    @Test
    fun rfc8032Vector1EmptyMessage() {
        val seed = hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")
        val wantPub = hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")
        val wantSig =
            hex(
                "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155" +
                    "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
            )

        val pair = Ed25519.keyPairFromSeed(seed)
        assertContentEquals(wantPub, pair.publicKey)
        val sig = Ed25519.sign(seed, byteArrayOf())
        assertContentEquals(wantSig, sig)
        assertTrue(Ed25519.verify(pair.publicKey, byteArrayOf(), sig))
        assertFalse(Ed25519.verify(pair.publicKey, byteArrayOf(1), sig))
    }

    @Test
    fun rfc8032Vector2SingleByte() {
        val seed = hex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb")
        val wantPub = hex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c")
        val msg = hex("72")
        val wantSig =
            hex(
                "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da" +
                    "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
            )

        val pair = Ed25519.keyPairFromSeed(seed)
        assertContentEquals(wantPub, pair.publicKey)
        val sig = Ed25519.sign(seed, msg)
        assertContentEquals(wantSig, sig)
        assertTrue(Ed25519.verify(wantPub, msg, sig))
    }

    @Test
    fun rfc8032Vector3TwoBytesAndNonCanonicalSignatureRejected() {
        val seed = hex("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7")
        val wantPub = hex("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025")
        val msg = hex("af82")
        val wantSig =
            hex(
                "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac" +
                    "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
            )

        val pair = Ed25519.keyPairFromSeed(seed)
        assertContentEquals(wantPub, pair.publicKey)
        val sig = Ed25519.sign(seed, msg)
        assertContentEquals(wantSig, sig)
        assertTrue(Ed25519.verify(wantPub, msg, sig))

        val forged = sig.copyOf()
        forged[63] = (forged[63].toInt() or 0x80).toByte()
        assertFalse(Ed25519.verify(wantPub, msg, forged))
    }

    @Test
    fun generatedKeyPairSignsAndVerifies() {
        val pair = Ed25519.generateKeyPair()
        assertEquals(Ed25519.SEED_SIZE, pair.seed.size)
        assertEquals(Ed25519.PUBLIC_KEY_SIZE, pair.publicKey.size)
        val msg = "ankidesk-device-challenge".encodeToByteArray()
        val sig = Ed25519.sign(pair.seed, msg)
        assertTrue(Ed25519.verify(pair.publicKey, msg, sig))
    }

    private fun hex(s: String): ByteArray =
        ByteArray(s.length / 2) { i ->
            s.substring(i * 2, i * 2 + 2).toInt(16).toByte()
        }
}
