package io.github.ankidesk.domain.auth

/** The authenticated AnkiDesk account. */
data class AccountUser(val id: String, val email: String, val emailVerified: Boolean, val locale: String)

/** Current authentication state observed by the UI shell. */
sealed interface SessionState {
    data object Loading : SessionState

    data class SignedOut(val serverUrl: String) : SessionState

    data class VerificationPending(val email: String, val serverUrl: String) : SessionState

    data class SignedIn(val user: AccountUser, val currentDeviceId: String?, val serverUrl: String, val authenticationEpoch: Long = 0L) :
        SessionState
}
