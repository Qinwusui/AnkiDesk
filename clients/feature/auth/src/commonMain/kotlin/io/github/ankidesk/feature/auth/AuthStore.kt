package io.github.ankidesk.feature.auth

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.LoginUseCase
import io.github.ankidesk.domain.auth.RegisterAccountUseCase
import io.github.ankidesk.domain.auth.VerifyEmailUseCase
import io.github.ankidesk.ui.mvi.Store

private const val MIN_EMAIL_LENGTH = 3
private const val MIN_PASSWORD_LENGTH = 8
private const val VERIFICATION_CODE_LENGTH = 6

enum class AuthMode {
    SignIn,
    SignUp,
    VerifyEmail,
}

data class AuthUiState(
    val mode: AuthMode = AuthMode.SignIn,
    val email: String = "",
    val password: String = "",
    val verificationCode: String = "",
    val isZh: Boolean = false,
    val busy: Boolean = false,
    val errorMessage: String? = null,
    val infoMessage: String? = null,
)

sealed interface AuthIntent {
    data class SetMode(val mode: AuthMode) : AuthIntent

    data class UpdateEmail(val email: String) : AuthIntent

    data class UpdatePassword(val password: String) : AuthIntent

    data class UpdateCode(val code: String) : AuthIntent

    data class SetLocale(val isZh: Boolean) : AuthIntent

    data object Submit : AuthIntent
}

sealed interface AuthEffect {
    data class SignedIn(val user: AccountUser) : AuthEffect
}

class AuthStore(
    private val registerAccount: RegisterAccountUseCase,
    private val verifyEmail: VerifyEmailUseCase,
    private val login: LoginUseCase,
    initialPendingEmail: String? = null,
    initialIsZh: Boolean = false,
    scope: CoroutineScope,
    private val storeScope: CoroutineScope = CoroutineScope(scope.coroutineContext + SupervisorJob(scope.coroutineContext[Job])),
) : Store<AuthUiState, AuthIntent, AuthEffect>(
        initialState =
            AuthUiState(
                mode = if (initialPendingEmail != null) AuthMode.VerifyEmail else AuthMode.SignIn,
                email = initialPendingEmail.orEmpty(),
                isZh = initialIsZh,
            ),
        scope = storeScope,
    ) {
    fun close() {
        reduce { it.copy(password = "", verificationCode = "") }
        storeScope.cancel()
    }

    override suspend fun handle(intent: AuthIntent) {
        when (intent) {
            is AuthIntent.SetMode -> {
                reduce { it.copy(mode = intent.mode, errorMessage = null, infoMessage = null) }
            }

            is AuthIntent.UpdateEmail -> {
                reduce { it.copy(email = intent.email, errorMessage = null) }
            }

            is AuthIntent.UpdatePassword -> {
                reduce { it.copy(password = intent.password, errorMessage = null) }
            }

            is AuthIntent.UpdateCode -> {
                reduce { it.copy(verificationCode = intent.code, errorMessage = null) }
            }

            is AuthIntent.SetLocale -> {
                reduce { it.copy(isZh = intent.isZh) }
            }

            AuthIntent.Submit -> {
                submit()
            }
        }
    }

    private suspend fun submit() {
        val current = state.value
        val strings = authStrings(current.isZh)
        val validationError = validateInputs(current, strings)
        if (validationError != null) {
            reduce { it.copy(errorMessage = validationError) }
            return
        }
        reduce { it.copy(busy = true, errorMessage = null, infoMessage = null) }
        try {
            when (current.mode) {
                AuthMode.SignIn -> handleSignIn(current, strings)
                AuthMode.SignUp -> handleSignUp(current, strings)
                AuthMode.VerifyEmail -> handleVerify(current)
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: AnkiException) {
            val nextMode = if (e.error is AnkiError.EmailNotVerified) AuthMode.VerifyEmail else current.mode
            reduce { it.copy(busy = false, mode = nextMode, errorMessage = mapAuthError(e.error, strings)) }
        }
    }

    private suspend fun handleSignIn(
        current: AuthUiState,
        @Suppress("UNUSED_PARAMETER") strings: AuthStrings,
    ) {
        val user = login(current.email.trim(), current.password)
        reduce { it.copy(busy = false, password = "") }
        emit(AuthEffect.SignedIn(user))
    }

    private suspend fun handleSignUp(current: AuthUiState, strings: AuthStrings) {
        val locale = if (current.isZh) "zh-CN" else "en"
        registerAccount(current.email.trim(), current.password, locale)
        reduce {
            it.copy(
                busy = false,
                mode = AuthMode.VerifyEmail,
                verificationCode = "",
                infoMessage = strings.verificationSentInfo,
            )
        }
    }

    private suspend fun handleVerify(current: AuthUiState) {
        val user = verifyEmail(current.email.trim(), current.verificationCode.trim())
        reduce { it.copy(busy = false, password = "", verificationCode = "") }
        emit(AuthEffect.SignedIn(user))
    }

    private fun validateInputs(s: AuthUiState, strings: AuthStrings): String? {
        val trimmedEmail = s.email.trim()
        return when {
            !trimmedEmail.contains("@") || trimmedEmail.length < MIN_EMAIL_LENGTH -> strings.invalidEmailMsg
            s.mode == AuthMode.SignUp && s.password.length < MIN_PASSWORD_LENGTH -> strings.shortPasswordMsg
            s.mode == AuthMode.SignIn && s.password.isEmpty() -> strings.invalidCredentialsMsg
            s.mode == AuthMode.VerifyEmail && s.verificationCode.trim().length != VERIFICATION_CODE_LENGTH -> strings.invalidCodeMsg
            else -> null
        }
    }
}
