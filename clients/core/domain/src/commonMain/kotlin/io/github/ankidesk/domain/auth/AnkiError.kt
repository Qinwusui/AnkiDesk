package io.github.ankidesk.domain.auth

/** Typed domain error categories mapped from network/server responses. */
sealed interface AnkiError {
    data class InvalidInput(val field: String?, val serverMessage: String) : AnkiError

    data object InvalidCredentials : AnkiError

    data class EmailNotVerified(val email: String) : AnkiError

    data object EmailAlreadyRegistered : AnkiError

    data object CaptchaRequired : AnkiError

    data object CaptchaFailed : AnkiError

    data object InvalidVerificationCode : AnkiError

    data class RateLimited(val retryAfterSeconds: Long) : AnkiError

    data object SessionExpired : AnkiError

    data object DeviceNotFound : AnkiError

    data class Network(val detail: String) : AnkiError

    data class Server(val detail: String) : AnkiError
}

/** Exception carrying an [AnkiError] across repository and use-case boundaries. */
class AnkiException(val error: AnkiError, message: String = error.toString(), cause: Throwable? = null) : Exception(message, cause)
