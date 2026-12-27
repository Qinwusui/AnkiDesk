package io.github.ankidesk.data

import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.database.createTestDatabase
import io.github.ankidesk.domain.auth.SessionState
import io.ktor.client.engine.mock.MockEngine
import io.ktor.client.engine.mock.respond
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.HttpStatusCode
import io.ktor.http.headersOf
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.nio.file.Files
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertIs
import kotlin.test.assertTrue

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class AuthenticationEpochTest {
    private val root = Files.createTempDirectory("ankidesk-auth-epoch").toFile()
    private val database = createTestDatabase(root.resolve("session.db"))
    private val logins = AtomicInteger()
    private val store =
        InMemorySessionStore(
            PersistedSession(accessToken = "initial", refreshToken = "refresh", userId = "a", userEmail = "a@example.com"),
        )
    private val http =
        createAnkiHttpClient(
            MockEngine { request ->
                val token = if (request.url.encodedPath.endsWith("refresh")) "refreshed" else "login-${logins.incrementAndGet()}"
                respond(
                    """{"access_token":"$token","token_type":"Bearer","expires_in":600,"refresh_token":"refresh",""" +
                        """"user":{"id":"a","email":"a@example.com","email_verified":true,"locale":"en"}}""",
                    HttpStatusCode.OK,
                    headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                )
            },
        )
    private val repository = DefaultAuthRepository(AnkiApiClient(http), store, DeviceCache(database))

    @AfterTest
    fun close() {
        http.close()
        database.close()
        root.deleteRecursively()
    }

    @Test
    fun sameAccountReauthenticationAndVerificationRejectEarlierSocketOwnership() =
        runTest {
            val old = repository.currentAuthenticationEpoch
            repository.login("a@example.com", "password")
            val loggedIn = repository.currentAuthenticationEpoch
            assertTrue(loggedIn > old)
            assertFalse(repository.invalidateLocalSession(old))
            assertEquals("login-1", store.load().accessToken)
            repository.verifyEmail("a@example.com", "123456")
            assertTrue(repository.currentAuthenticationEpoch > loggedIn)
            assertFalse(repository.invalidateLocalSession(loggedIn))
            assertIs<SessionState.SignedIn>(repository.observeSession().first())
        }

    @Test
    fun routineRefreshKeepsTheEpochSoALegitimateKickStillInvalidatesIt() =
        runTest {
            val owner = repository.currentAuthenticationEpoch
            repository.tokenForSession("initial")
            assertEquals("refreshed", store.load().accessToken)
            assertEquals(owner, repository.currentAuthenticationEpoch)
            assertTrue(repository.invalidateLocalSession(owner))
            assertIs<SessionState.SignedOut>(repository.observeSession().first())
        }

    @Test
    fun stoppedConnectionCannotInvalidateEvenAMatchingAuthenticationEpoch() =
        runTest {
            assertFalse(repository.invalidateLocalSession(repository.currentAuthenticationEpoch) { false })
            assertEquals("initial", store.load().accessToken)
        }
}
