package io.github.ankidesk.data

import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.database.createTestDatabase
import io.ktor.client.engine.mock.MockEngine
import io.ktor.client.engine.mock.respond
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.HttpStatusCode
import io.ktor.http.headersOf
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.nio.file.Files
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class LocalInvalidationOwnershipTest {
    @Test
    fun cancellingAnOldKickMustNotEraseAReplacementAccount() =
        runBlocking {
            val temp = Files.createTempDirectory("ankidesk-invalidation-probe").toFile()
            val database = createTestDatabase(File(temp, "probe.db"))
            val store = PausedSessionStore()
            val http =
                createAnkiHttpClient(
                    MockEngine {
                        respond(
                            """{"access_token":"b-access","token_type":"Bearer","expires_in":600,"refresh_token":"b-refresh",""" +
                                """"user":{"id":"b","email":"b@example.com","email_verified":true,"locale":"en"}}""",
                            HttpStatusCode.OK,
                            headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                        )
                    },
                )
            try {
                val repo = DefaultAuthRepository(AnkiApiClient(http), store, DeviceCache(database))
                val invalidation =
                    async(Dispatchers.Default) {
                        store.pausedThread = Thread.currentThread()
                        repo.invalidateLocalSession()
                    }
                assertTrue(store.loadedA.await(3, TimeUnit.SECONDS))
                val login = async { repo.login("b@example.com", "password") }
                val loginCompletedWhileOldMutationWasPaused =
                    withTimeoutOrNull(200) {
                        login.await()
                        true
                    } ?: false
                // Account lifecycle stop cancels the old signaling loop when B signs in.
                invalidation.cancel()
                store.releaseA.countDown()
                invalidation.join()
                login.await()
                assertEquals(
                    "b-access",
                    store.load().accessToken,
                    "A cancelled kick from account A must preserve the newly authenticated B session",
                )
                assertFalse(loginCompletedWhileOldMutationWasPaused, "All session mutations must share serialization")
            } finally {
                store.releaseA.countDown()
                http.close()
                database.close()
                temp.deleteRecursively()
            }
        }
}

private class PausedSessionStore : SessionStore {
    @Volatile private var current =
        PersistedSession(accessToken = "a-access", refreshToken = "a-refresh", userId = "a", userEmail = "a@example.com")

    @Volatile var pausedThread: Thread? = null
    val loadedA = CountDownLatch(1)
    val releaseA = CountDownLatch(1)
    private val pausedOnce = AtomicBoolean(false)

    override fun load(): PersistedSession {
        val snapshot = current
        if (Thread.currentThread() === pausedThread && pausedOnce.compareAndSet(false, true)) {
            loadedA.countDown()
            check(releaseA.await(5, TimeUnit.SECONDS))
        }
        return snapshot
    }

    override fun save(session: PersistedSession) {
        current = session
    }
}
