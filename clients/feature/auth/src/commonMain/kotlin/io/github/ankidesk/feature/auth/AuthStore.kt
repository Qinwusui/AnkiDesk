package io.github.ankidesk.feature.auth

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.LoginUseCase
import io.github.ankidesk.domain.auth.RegisterAccountUseCase
import io.github.ankidesk.domain.auth.RequestSliderCaptchaUseCase
import io.github.ankidesk.domain.auth.SliderCaptchaAnswer
import io.github.ankidesk.domain.auth.SliderCaptchaChallenge
import io.github.ankidesk.domain.auth.SliderTrailPoint
import io.github.ankidesk.domain.auth.VerifyEmailUseCase
import io.github.ankidesk.domain.auth.VerifySliderCaptchaUseCase
import io.github.ankidesk.ui.mvi.Store

private const val MIN_EMAIL_LENGTH = 3
private const val MIN_PASSWORD_LENGTH = 8
private const val VERIFICATION_CODE_LENGTH = 6
private const val DEFAULT_COOLDOWN_SECONDS = 60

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
    val cooldownSeconds: Int = 0,
    val captchaChallenge: SliderCaptchaChallenge? = null,
    val captchaLoading: Boolean = false,
    val captchaError: String? = null,
    val errorMessage: String? = null,
    val infoMessage: String? = null,
)

sealed interface AuthIntent {
    data class SetMode(val mode: AuthMode) : AuthIntent

    data class UpdateEmail(val email: String) : AuthIntent

    data class UpdatePassword(val password: String) : AuthIntent

    data class UpdateCode(val code: String) : AuthIntent

    data class SetLocale(val isZh: Boolean) : AuthIntent

    data class SubmitCaptcha(val x: Int, val durationMs: Long, val trail: List<SliderTrailPoint>) : AuthIntent

    data object RefreshCaptcha : AuthIntent

    data object DismissCaptcha : AuthIntent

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
    private val requestSliderCaptcha: RequestSliderCaptchaUseCase? = null,
    private val verifySliderCaptcha: VerifySliderCaptchaUseCase? = null,
    private val cooldownDurationSeconds: Int = DEFAULT_COOLDOWN_SECONDS,
) : Store<AuthUiState, AuthIntent, AuthEffect>(
        initialState =
            AuthUiState(
                mode = if (initialPendingEmail != null) AuthMode.VerifyEmail else AuthMode.SignIn,
                email = initialPendingEmail.orEmpty(),
                isZh = initialIsZh,
            ),
        scope = storeScope,
    ) {
    private var cooldownJob: Job? = null

    fun close() {
        cooldownJob?.cancel()
        cooldownJob = null
        reduce { it.copy(password = "", verificationCode = "", captchaChallenge = null, captchaLoading = false) }
        storeScope.cancel()
    }

    override suspend fun handle(intent: AuthIntent) {
        when (intent) {
            is AuthIntent.SetMode -> {
                reduce {
                    it.copy(
                        mode = intent.mode,
                        errorMessage = null,
                        infoMessage = null,
                        captchaChallenge = null,
                        captchaLoading = false,
                        captchaError = null,
                    )
                }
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

            AuthIntent.RefreshCaptcha -> {
                loadCaptchaChallenge(authStrings(state.value.isZh), keepError = null)
            }

            AuthIntent.DismissCaptcha -> {
                reduce { it.copy(captchaChallenge = null, captchaLoading = false, captchaError = null) }
            }

            is AuthIntent.SubmitCaptcha -> {
                submitCaptcha(intent)
            }

            AuthIntent.Submit -> {
                submit()
            }
        }
    }

    private suspend fun submit() {
        val current = state.value
        val strings = authStrings(current.isZh)
        if (current.mode == AuthMode.SignUp && current.cooldownSeconds > 0) {
            reduce { it.copy(errorMessage = strings.resendCooldownFmt(current.cooldownSeconds)) }
            return
        }
        val validationError = validateInputs(current, strings)
        if (validationError != null) {
            reduce { it.copy(errorMessage = validationError) }
            return
        }
        if (current.mode == AuthMode.SignUp && requestSliderCaptcha != null && verifySliderCaptcha != null) {
            reduce { it.copy(errorMessage = null, infoMessage = null) }
            loadCaptchaChallenge(strings, keepError = null)
            return
        }
        reduce { it.copy(busy = true, errorMessage = null, infoMessage = null) }
        try {
            when (current.mode) {
                AuthMode.SignIn -> handleSignIn(current)
                AuthMode.SignUp -> handleSignUp(current, strings, captchaToken = null)
                AuthMode.VerifyEmail -> handleVerify(current)
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: AnkiException) {
            handleAuthException(e.error, current.mode, strings)
        }
    }

    private suspend fun loadCaptchaChallenge(strings: AuthStrings, keepError: String?) {
        val loader = requestSliderCaptcha ?: return
        reduce { it.copy(captchaLoading = true, captchaError = keepError) }
        try {
            val challenge = loader("register")
            reduce { it.copy(captchaChallenge = challenge, captchaLoading = false, captchaError = keepError) }
        } catch (e: CancellationException) {
            throw e
        } catch (e: AnkiException) {
            val err = e.error
            if (err is AnkiError.RateLimited) {
                val secs = err.retryAfterSeconds.coerceIn(1L, 3600L).toInt()
                startCooldown(secs)
                reduce {
                    it.copy(
                        captchaChallenge = null,
                        captchaLoading = false,
                        captchaError = null,
                        errorMessage = strings.rateLimitedMsg,
                    )
                }
            } else {
                reduce {
                    it.copy(
                        captchaChallenge = null,
                        captchaLoading = false,
                        captchaError = null,
                        errorMessage = mapAuthError(err, strings),
                    )
                }
            }
        }
    }

    private suspend fun submitCaptcha(intent: AuthIntent.SubmitCaptcha) {
        val current = state.value
        val challenge = current.captchaChallenge ?: return
        val verifier = verifySliderCaptcha ?: return
        val strings = authStrings(current.isZh)
        reduce { it.copy(captchaLoading = true, captchaError = null) }
        try {
            val token =
                verifier(
                    SliderCaptchaAnswer(
                        challengeId = challenge.challengeId,
                        x = intent.x,
                        durationMs = intent.durationMs,
                        trail = intent.trail,
                    ),
                )
            reduce { it.copy(captchaChallenge = null, captchaLoading = false, captchaError = null, busy = true) }
            handleSignUp(state.value, strings, captchaToken = token)
        } catch (e: CancellationException) {
            throw e
        } catch (e: AnkiException) {
            val err = e.error
            when (err) {
                AnkiError.CaptchaFailed, AnkiError.CaptchaRequired -> {
                    loadCaptchaChallenge(strings, keepError = strings.captchaFailedMsg)
                }

                is AnkiError.RateLimited -> {
                    val secs = err.retryAfterSeconds.coerceIn(1L, 3600L).toInt()
                    startCooldown(secs)
                    reduce {
                        it.copy(
                            busy = false,
                            captchaChallenge = null,
                            captchaLoading = false,
                            captchaError = null,
                            errorMessage = strings.rateLimitedMsg,
                        )
                    }
                }

                else -> {
                    reduce {
                        it.copy(
                            busy = false,
                            captchaChallenge = null,
                            captchaLoading = false,
                            captchaError = null,
                            errorMessage = mapAuthError(err, strings),
                        )
                    }
                }
            }
        }
    }

    private suspend fun handleSignIn(current: AuthUiState) {
        val user = login(current.email.trim(), current.password)
        reduce { it.copy(busy = false, password = "") }
        emit(AuthEffect.SignedIn(user))
    }

    private suspend fun handleSignUp(current: AuthUiState, strings: AuthStrings, captchaToken: String?) {
        val locale = if (current.isZh) "zh-CN" else "en"
        registerAccount(current.email.trim(), current.password, locale, captchaToken)
        startCooldown(cooldownDurationSeconds)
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

    private fun handleAuthException(error: AnkiError, mode: AuthMode, strings: AuthStrings) {
        if (error is AnkiError.RateLimited) {
            val secs = error.retryAfterSeconds.coerceIn(1L, 3600L).toInt()
            startCooldown(secs)
        }
        val nextMode = if (error is AnkiError.EmailNotVerified) AuthMode.VerifyEmail else mode
        reduce { it.copy(busy = false, mode = nextMode, errorMessage = mapAuthError(error, strings)) }
    }

    private fun startCooldown(seconds: Int) {
        if (seconds <= 0) return
        cooldownJob?.cancel()
        reduce { it.copy(cooldownSeconds = seconds) }
        cooldownJob =
            storeScope.launch {
                var rem = seconds
                while (rem > 0) {
                    delay(1_000L)
                    rem--
                    reduce { it.copy(cooldownSeconds = rem) }
                }
            }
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
