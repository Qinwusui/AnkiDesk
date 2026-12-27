package io.github.ankidesk.session

import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.CpaceEncoding

internal object CpaceSessionAuth {
    private val RESPONDER_LABEL = "ankidesk-cpace-responder".encodeToByteArray()
    private val INITIATOR_LABEL = "ankidesk-cpace-initiator".encodeToByteArray()

    fun buildChannelIdentifier(
        sessionId: String,
        controllerDeviceId: String,
        hostDeviceId: String,
        initiatorFingerprint: String,
        responderFingerprint: String,
    ): ByteArray =
        CpaceEncoding.lvCat(
            sessionId.encodeToByteArray(),
            controllerDeviceId.encodeToByteArray(),
            hostDeviceId.encodeToByteArray(),
            initiatorFingerprint.lowercase().encodeToByteArray(),
            responderFingerprint.lowercase().encodeToByteArray(),
        )

    fun deriveResponderMac(sessionKey: ByteArray, ci: ByteArray): ByteArray =
        (RESPONDER_LABEL + sessionKey + ci).toByteString().sha512().toByteArray()

    fun deriveInitiatorMac(sessionKey: ByteArray, ci: ByteArray): ByteArray =
        (INITIATOR_LABEL + sessionKey + ci).toByteString().sha512().toByteArray()

    fun constantTimeEquals(a: ByteArray, b: ByteArray): Boolean {
        if (a.size != b.size) return false
        var diff = 0
        for (i in a.indices) {
            diff = diff or (a[i].toInt() xor b[i].toInt())
        }
        return diff == 0
    }
}
