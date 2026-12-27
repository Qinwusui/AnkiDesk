package io.github.ankidesk.crypto

import okio.ByteString.Companion.toByteString

/** Which side of the exchange the caller is. It fixes the order of the two shares in the transcript. */
enum class CpaceRole { Initiator, Responder }

/** The peer's share is malformed or a low-order point. The exchange must be aborted. */
class InvalidPeerShareException(message: String) : IllegalArgumentException(message)

/**
 * One run of the CPace password-authenticated key exchange for one party, with the X25519
 * group and SHA-512 in initiator-responder mode, as specified in draft-irtf-cfrg-cpace.
 *
 * Both parties derive the same 64-byte key only if they used the same password related
 * string. Someone who relays or observes the messages learns nothing that allows testing
 * password guesses offline.
 */
class CpaceExchange private constructor(private val scalar: ByteArray, private val ownShare: ByteArray, private val sid: ByteArray) {
    /** The 32-byte message to send to the peer. */
    val share: ByteArray get() = ownShare.copyOf()

    /**
     * Computes the 64-byte session key from the peer's share. [ownAd] and [peerAd] are the
     * associated data each party sent along with its share.
     *
     * @throws InvalidPeerShareException if the peer's share must be rejected.
     */
    fun finish(role: CpaceRole, ownAd: ByteArray, peerShare: ByteArray, peerAd: ByteArray): ByteArray {
        if (peerShare.size != SHARE_SIZE) throw InvalidPeerShareException("peer share must be $SHARE_SIZE bytes")
        val k = Curve25519.x25519(scalar, peerShare)
        if (Curve25519.isAllZero(k)) throw InvalidPeerShareException("peer share is a low-order point")

        val own = CpaceEncoding.lvCat(ownShare, ownAd)
        val peer = CpaceEncoding.lvCat(peerShare, peerAd)
        val transcript =
            when (role) {
                CpaceRole.Initiator -> own + peer
                CpaceRole.Responder -> peer + own
            }
        val key = sha512(CpaceEncoding.lvCat(DSI_ISK, sid, k) + transcript)
        k.fill(0)
        return key
    }

    companion object {
        const val SHARE_SIZE = 32
        const val KEY_SIZE = 64

        private const val SHA512_BLOCK_SIZE = 128
        private val DSI = "CPace255".encodeToByteArray()
        private val DSI_ISK = "CPace255_ISK".encodeToByteArray()

        /**
         * Begins an exchange. [prs] is the password related string, [ci] the channel identifier
         * and [sid] the session identifier; both parties must use equal values.
         */
        fun start(prs: ByteArray, ci: ByteArray, sid: ByteArray): CpaceExchange =
            startWithScalar(secureRandomBytes(SHARE_SIZE), prs, ci, sid)

        internal fun startWithScalar(scalar: ByteArray, prs: ByteArray, ci: ByteArray, sid: ByteArray): CpaceExchange {
            val generator = calculateGenerator(prs, ci, sid)
            return CpaceExchange(scalar.copyOf(), Curve25519.x25519(scalar, generator), sid.copyOf())
        }

        /** Derives the secret generator of the exchange from the password. */
        internal fun calculateGenerator(prs: ByteArray, ci: ByteArray, sid: ByteArray): ByteArray {
            val hash = sha512(CpaceEncoding.generatorString(DSI, prs, ci, sid, SHA512_BLOCK_SIZE))
            return Curve25519.elligator2(hash.copyOf(Curve25519.SIZE))
        }

        private fun sha512(data: ByteArray): ByteArray = data.toByteString().sha512().toByteArray()
    }
}
