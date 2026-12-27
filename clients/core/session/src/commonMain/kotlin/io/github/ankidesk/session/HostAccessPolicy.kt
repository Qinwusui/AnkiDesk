package io.github.ankidesk.session

import io.github.ankidesk.crypto.secureRandomBytes
import io.github.ankidesk.domain.session.LocalTemporaryPassword
import io.github.ankidesk.domain.session.MIN_HOST_PASSWORD_LENGTH
import kotlin.time.ComparableTimeMark
import kotlin.time.Duration.Companion.seconds
import kotlin.time.TimeSource

private const val TEMPORARY_DIGITS = 8
private const val UINT8_MASK = 255
private const val UNBIASED_DIGIT_LIMIT = 250
internal const val SESSION_SECRET_BYTES = 32
private val TEMPORARY_RECOVERY_WINDOW = 30.seconds

/** Modified only on the host lifecycle queue. Temporary passwords and resume tickets are never persisted. */
internal class HostAccessPolicy {
    var permanent = ""
        private set
    var required = false
        private set
    var configured = false
        private set
    var revision = 0L
        private set
    var temporary = newTemporaryPassword()
        private set
    private var resume: HostResumeTicket? = null

    fun setPermanent(password: String) = replace(password, required)

    fun setRequired(value: Boolean) = replace(permanent, value)

    fun replace(password: String, mustEnterPassword: Boolean) {
        require(password.isEmpty() || password.length >= MIN_HOST_PASSWORD_LENGTH) {
            "Access password must be at least $MIN_HOST_PASSWORD_LENGTH characters"
        }
        if (permanent != password || required != mustEnterPassword) {
            revision++
            invalidateResume()
        }
        permanent = password
        required = mustEnterPassword
        configured = true
    }

    fun rotateTemporary() {
        var code = newTemporaryPassword()
        while (code.value == temporary.value) code = newTemporaryPassword()
        temporary = code
        revision++
    }

    fun clear() {
        permanent = ""
        required = false
        configured = false
        invalidateResume()
        rotateTemporary()
    }

    fun issueResume(sessionId: String, peerId: String): ByteArray {
        invalidateResume()
        val bytes = secureRandomBytes(SESSION_SECRET_BYTES)
        resume = HostResumeTicket(sessionId, peerId, bytes)
        return bytes
    }

    fun resumeFor(sessionId: String, peerId: String): ByteArray? =
        resume
            ?.takeIf {
                it.sessionId == sessionId && it.peerId == peerId && it.expires?.hasPassedNow() != true
            }?.secret

    fun onSessionClosed(sessionId: String) {
        resume?.takeIf { it.sessionId == sessionId && it.expires == null }?.expires =
            TimeSource.Monotonic.markNow() + TEMPORARY_RECOVERY_WINDOW
    }

    fun invalidateResume(sessionId: String? = null) {
        resume?.takeIf { sessionId == null || it.sessionId == sessionId }?.let {
            it.secret.fill(0)
            resume = null
        }
    }
}

private class HostResumeTicket(val sessionId: String, val peerId: String, val secret: ByteArray) {
    var expires: ComparableTimeMark? = null
}

private fun newTemporaryPassword(): LocalTemporaryPassword {
    val text =
        buildString {
            while (length < TEMPORARY_DIGITS) {
                for (byte in secureRandomBytes(TEMPORARY_DIGITS)) {
                    val unsigned = byte.toInt() and UINT8_MASK
                    if (unsigned < UNBIASED_DIGIT_LIMIT && length < TEMPORARY_DIGITS) append(unsigned % 10)
                }
            }
        }
    return LocalTemporaryPassword(text)
}
