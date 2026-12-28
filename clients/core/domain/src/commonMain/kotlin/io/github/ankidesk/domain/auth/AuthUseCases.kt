package io.github.ankidesk.domain.auth

import kotlinx.coroutines.flow.Flow

class ObserveSessionUseCase(private val repository: AuthRepository) {
    operator fun invoke(): Flow<SessionState> = repository.observeSession()
}

class RegisterAccountUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(email: String, password: String, locale: String, captchaToken: String? = null) {
        repository.register(email, password, locale, captchaToken)
    }
}

class RequestSliderCaptchaUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(purpose: String = "register"): SliderCaptchaChallenge =
        repository.requestSliderCaptcha(purpose)
}

class VerifySliderCaptchaUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(answer: SliderCaptchaAnswer): String =
        repository.verifySliderCaptcha(answer)
}

class VerifyEmailUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(email: String, code: String): AccountUser = repository.verifyEmail(email, code)
}

class LoginUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(email: String, password: String): AccountUser = repository.login(email, password)
}

class LogoutUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke() {
        repository.logout()
    }
}

class UpdateServerUrlUseCase(private val repository: AuthRepository) {
    suspend operator fun invoke(serverUrl: String) {
        repository.setServerUrl(serverUrl)
    }
}
