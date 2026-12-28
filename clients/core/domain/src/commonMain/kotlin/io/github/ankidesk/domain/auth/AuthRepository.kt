package io.github.ankidesk.domain.auth

import kotlinx.coroutines.flow.Flow

interface AuthRepository {
    fun observeSession(): Flow<SessionState>

    suspend fun register(email: String, password: String, locale: String, captchaToken: String? = null)

    suspend fun requestSliderCaptcha(purpose: String = "register"): SliderCaptchaChallenge =
        error("slider captcha unsupported")

    suspend fun verifySliderCaptcha(answer: SliderCaptchaAnswer): String =
        error("slider captcha unsupported")

    suspend fun verifyEmail(email: String, code: String): AccountUser

    suspend fun login(email: String, password: String): AccountUser

    suspend fun logout()

    suspend fun setServerUrl(serverUrl: String)
}
