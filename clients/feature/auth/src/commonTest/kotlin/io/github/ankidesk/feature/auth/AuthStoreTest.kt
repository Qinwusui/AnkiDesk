package io.github.ankidesk.feature.auth

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.auth.LoginUseCase
import io.github.ankidesk.domain.auth.RegisterAccountUseCase
import io.github.ankidesk.domain.auth.RequestSliderCaptchaUseCase
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.auth.SliderCaptchaAnswer
import io.github.ankidesk.domain.auth.SliderCaptchaChallenge
import io.github.ankidesk.domain.auth.SliderTrailPoint
import io.github.ankidesk.domain.auth.VerifyEmailUseCase
import io.github.ankidesk.domain.auth.VerifySliderCaptchaUseCase
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull

private class FakeAuthRepository : AuthRepository {
    val session = MutableStateFlow<SessionState>(SessionState.SignedOut("http://192.0.2.18:8090"))
    var failUnverified = false
    var failAlreadyRegistered = false
    var failCaptchaOnce = false
    var failRateLimitedSeconds = 0L
    var lastCaptchaToken: String? = null
    var challengeCalls = 0
    var registerCalls = 0

    override fun observeSession(): Flow<SessionState> = session

    override suspend fun requestSliderCaptcha(purpose: String): SliderCaptchaChallenge {
        challengeCalls++
        return SliderCaptchaChallenge("ch-$challengeCalls", 300, 150, 48, 30, "AA==", "AQ==", 120)
    }

    override suspend fun verifySliderCaptcha(answer: SliderCaptchaAnswer): String {
        if (failCaptchaOnce) {
            failCaptchaOnce = false
            throw AnkiException(AnkiError.CaptchaFailed)
        }
        return "pass-${answer.challengeId}"
    }

    override suspend fun register(email: String, password: String, locale: String, captchaToken: String?) {
        registerCalls++
        lastCaptchaToken = captchaToken
        if (failRateLimitedSeconds > 0) {
            val s = failRateLimitedSeconds
            failRateLimitedSeconds = 0
            throw AnkiException(AnkiError.RateLimited(s))
        }
        if (failAlreadyRegistered) throw AnkiException(AnkiError.EmailAlreadyRegistered)
        session.value = SessionState.VerificationPending(email, "http://192.0.2.18:8090")
    }

    override suspend fun verifyEmail(email: String, code: String): AccountUser =
        AccountUser("u1", email, emailVerified = true, locale = "en")

    override suspend fun login(email: String, password: String): AccountUser {
        if (failUnverified) throw AnkiException(AnkiError.EmailNotVerified(email))
        return AccountUser("u1", email, emailVerified = true, locale = "en")
    }

    override suspend fun logout() = Unit

    override suspend fun setServerUrl(serverUrl: String) = Unit
}

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class AuthStoreTest {
    @Test
    fun errorsNeverEchoEndpointOrResponseDetails() {
        val detail = "https://internal.example:9443/private"
        for (zh in listOf(true, false)) {
            val strings = authStrings(zh)
            assertEquals(strings.networkErrorMsg, mapAuthError(AnkiError.Network(detail), strings))
            assertEquals(strings.requestErrorMsg, mapAuthError(AnkiError.Server(detail), strings))
            assertEquals(strings.invalidInputMsg, mapAuthError(AnkiError.InvalidInput(null, detail), strings))
        }
    }

    @Test
    fun closingDestinationClearsSecretsAndStopsOnlyItsActor() =
        runTest {
            val repo = FakeAuthRepository()
            val store =
                AuthStore(
                    RegisterAccountUseCase(repo),
                    VerifyEmailUseCase(repo),
                    LoginUseCase(repo),
                    scope = backgroundScope,
                )
            store.dispatch(AuthIntent.UpdatePassword("secret123"))
            runCurrent()
            store.close()
            store.dispatch(AuthIntent.UpdatePassword("stale"))
            runCurrent()
            assertEquals("", store.state.value.password)
            assertEquals(true, backgroundScope.isActive)
        }

    @Test
    fun signUpTransitionsToVerifyModeAndCompletes() =
        runTest {
            val repo = FakeAuthRepository()
            val store =
                AuthStore(
                    registerAccount = RegisterAccountUseCase(repo),
                    verifyEmail = VerifyEmailUseCase(repo),
                    login = LoginUseCase(repo),
                    scope = backgroundScope,
                )

            store.dispatch(AuthIntent.SetMode(AuthMode.SignUp))
            store.dispatch(AuthIntent.UpdateEmail("alice@example.com"))
            store.dispatch(AuthIntent.UpdatePassword("password123"))
            store.dispatch(AuthIntent.Submit)

            val verifyState = store.state.first { it.mode == AuthMode.VerifyEmail }
            assertNotNull(verifyState.infoMessage)

            store.dispatch(AuthIntent.UpdateCode("123456"))
            store.dispatch(AuthIntent.Submit)
            val effect = store.effects.first()
            assertEquals(AuthEffect.SignedIn(AccountUser("u1", "alice@example.com", true, "en")), effect)
        }

    @Test
    fun unverifiedLoginSwitchesToVerifyMode() =
        runTest {
            val repo = FakeAuthRepository().apply { failUnverified = true }
            val store =
                AuthStore(
                    registerAccount = RegisterAccountUseCase(repo),
                    verifyEmail = VerifyEmailUseCase(repo),
                    login = LoginUseCase(repo),
                    scope = backgroundScope,
                )

            store.dispatch(AuthIntent.UpdateEmail("pending@example.com"))
            store.dispatch(AuthIntent.UpdatePassword("password123"))
            store.dispatch(AuthIntent.Submit)

            val state = store.state.first { it.mode == AuthMode.VerifyEmail }
            assertNotNull(state.errorMessage)
        }

    @Test
    fun alreadyRegisteredSignUpStaysOnSignUpWithLocalizedError() =
        runTest {
            for (isZh in listOf(true, false)) {
                val repo = FakeAuthRepository().apply { failAlreadyRegistered = true }
                val store =
                    AuthStore(
                        registerAccount = RegisterAccountUseCase(repo),
                        verifyEmail = VerifyEmailUseCase(repo),
                        login = LoginUseCase(repo),
                        initialIsZh = isZh,
                        scope = backgroundScope,
                    )

                store.dispatch(AuthIntent.SetMode(AuthMode.SignUp))
                store.dispatch(AuthIntent.UpdateEmail("existing@example.com"))
                store.dispatch(AuthIntent.UpdatePassword("password123"))
                store.dispatch(AuthIntent.Submit)
                runCurrent()

                assertEquals(AuthMode.SignUp, store.state.value.mode)
                assertEquals(authStrings(isZh).emailAlreadyRegisteredMsg, store.state.value.errorMessage)
                store.close()
            }
        }

    @Test
    fun sliderCaptchaVerifiesBeforeRegisterAndEnforcesCooldown() =
        runTest {
            val repo = FakeAuthRepository().apply { failCaptchaOnce = true }
            val store =
                AuthStore(
                    registerAccount = RegisterAccountUseCase(repo),
                    verifyEmail = VerifyEmailUseCase(repo),
                    login = LoginUseCase(repo),
                    initialIsZh = true,
                    scope = backgroundScope,
                    requestSliderCaptcha = RequestSliderCaptchaUseCase(repo),
                    verifySliderCaptcha = VerifySliderCaptchaUseCase(repo),
                    cooldownDurationSeconds = 2,
                )

            store.dispatch(AuthIntent.SetMode(AuthMode.SignUp))
            store.dispatch(AuthIntent.UpdateEmail("new@example.com"))
            store.dispatch(AuthIntent.UpdatePassword("password123"))
            store.dispatch(AuthIntent.Submit)
            runCurrent()
            assertEquals("ch-1", store.state.value.captchaChallenge?.challengeId)

            // First captcha attempt fails -> refreshes to ch-2 with inline error.
            store.dispatch(AuthIntent.SubmitCaptcha(10, 400, listOf(SliderTrailPoint(0, 0, 0))))
            runCurrent()
            assertEquals("ch-2", store.state.value.captchaChallenge?.challengeId)
            assertEquals(authStrings(true).captchaFailedMsg, store.state.value.captchaError)
            assertEquals(0, repo.registerCalls)

            // Second attempt succeeds -> sends captchaToken, enters VerifyEmail, starts cooldown.
            store.dispatch(AuthIntent.SubmitCaptcha(120, 420, listOf(SliderTrailPoint(0, 0, 0))))
            runCurrent()
            assertEquals(null, store.state.value.captchaChallenge)
            assertEquals(AuthMode.VerifyEmail, store.state.value.mode)
            assertEquals("pass-ch-2", repo.lastCaptchaToken)
            assertEquals(2, store.state.value.cooldownSeconds)

            // Going back to SignUp during cooldown blocks new submit.
            store.dispatch(AuthIntent.SetMode(AuthMode.SignUp))
            store.dispatch(AuthIntent.Submit)
            runCurrent()
            assertEquals(2, repo.challengeCalls)

            // RateLimited syncs cooldown.
            testScheduler.advanceTimeBy(2_500L)
            runCurrent()
            assertEquals(0, store.state.value.cooldownSeconds)
            repo.failRateLimitedSeconds = 45L
            store.dispatch(AuthIntent.Submit)
            runCurrent()
            store.dispatch(AuthIntent.SubmitCaptcha(120, 420, listOf(SliderTrailPoint(0, 0, 0))))
            runCurrent()
            assertEquals(45, store.state.value.cooldownSeconds)
            assertEquals(null, store.state.value.captchaChallenge)
            store.close()
        }
}
