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
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.auth.VerifyEmailUseCase
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull

private class FakeAuthRepository : AuthRepository {
    val session = MutableStateFlow<SessionState>(SessionState.SignedOut("http://192.0.2.18:8080"))
    var failUnverified = false

    override fun observeSession(): Flow<SessionState> = session

    override suspend fun register(email: String, password: String, locale: String) {
        session.value = SessionState.VerificationPending(email, "http://192.0.2.18:8080")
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
        val detail = "https://internal.example:8443/private"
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
}
