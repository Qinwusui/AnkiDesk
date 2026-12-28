package io.github.ankidesk.domain.auth

/** The authenticated AnkiDesk account. */
data class AccountUser(val id: String, val email: String, val emailVerified: Boolean, val locale: String)

/** Server-issued slider puzzle challenge. */
data class SliderCaptchaChallenge(
    val challengeId: String,
    val width: Int,
    val height: Int,
    val pieceSize: Int,
    val y: Int,
    val bgPng: String,
    val piecePng: String,
    val expiresIn: Int,
)

/** Single pointer sample [dx, dy, dtMs] along a slider drag. */
data class SliderTrailPoint(val dx: Int, val dy: Int, val dtMs: Int)

/** Completed slider puzzle submission sent to /v1/captcha/verify. */
data class SliderCaptchaAnswer(
    val challengeId: String,
    val x: Int,
    val durationMs: Long,
    val trail: List<SliderTrailPoint>,
)

/** Current authentication state observed by the UI shell. */
sealed interface SessionState {
    data object Loading : SessionState

    data class SignedOut(val serverUrl: String) : SessionState

    data class VerificationPending(val email: String, val serverUrl: String) : SessionState

    data class SignedIn(val user: AccountUser, val currentDeviceId: String?, val serverUrl: String, val authenticationEpoch: Long = 0L) :
        SessionState
}
