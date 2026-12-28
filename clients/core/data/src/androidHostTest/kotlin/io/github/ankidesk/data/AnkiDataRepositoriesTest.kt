package io.github.ankidesk.data

import io.ktor.client.engine.mock.MockEngine
import io.ktor.client.engine.mock.respond
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.HttpStatusCode
import io.ktor.http.headersOf
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.database.createTestDatabase
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.device.DevicePlatform
import java.io.File
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertIs

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class AnkiDataRepositoriesTest {
    private val tempDir = File(System.getProperty("java.io.tmpdir"), "ankidesk-data-test-${System.nanoTime()}")
    private val database = createTestDatabase(File(tempDir, "ankidesk.db"))
    private val deviceCache = DeviceCache(database)

    @AfterTest
    fun tearDown() {
        database.close()
        tempDir.deleteRecursively()
    }

    @Test
    fun loginRegistersDeviceRefreshesCacheAndClearsOnLogout() =
        runTest {
            var loggedOut = false
            val engine =
                MockEngine { req ->
                    val jsonHeaders = headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString())
                    when (req.url.encodedPath) {
                        "/v1/auth/login" -> {
                            respond(
                                """{"access_token":"acc-1","token_type":"Bearer","expires_in":600,""" +
                                    """"refresh_token":"ref-1","user":{"id":"u1","email":"a@b.c","email_verified":true,"locale":"en"}}""",
                                HttpStatusCode.OK,
                                jsonHeaders,
                            )
                        }

                        "/v1/devices" -> {
                            if (req.method.value == "POST") {
                                respond(
                                    """{"id":"d1","name":"Mac mini","platform":"macos","online":true,""" +
                                        """"last_seen_at":"2026-11-25T12:00:00Z"}""",
                                    HttpStatusCode.OK,
                                    jsonHeaders,
                                )
                            } else {
                                respond(
                                    """{"devices":[{"id":"d1","name":"Mac mini","platform":"macos","online":true,""" +
                                        """"last_seen_at":"2026-11-25T12:00:00Z"}]}""",
                                    HttpStatusCode.OK,
                                    jsonHeaders,
                                )
                            }
                        }

                        "/v1/devices/d1/offline", "/v1/auth/logout" -> {
                            if (req.url.encodedPath == "/v1/auth/logout") loggedOut = true
                            respond("", HttpStatusCode.NoContent)
                        }

                        else -> {
                            respond("{}", HttpStatusCode.NotFound, jsonHeaders)
                        }
                    }
                }

            val store = InMemorySessionStore()
            val api = AnkiApiClient(createAnkiHttpClient(engine))
            val authRepo = DefaultAuthRepository(api, store, deviceCache)
            val deviceRepo = DefaultDeviceRepository(api, authRepo, store, deviceCache, { "Mac mini" }, { DevicePlatform.MacOs })

            authRepo.login("a@b.c", "password123")
            val signedIn = assertIs<SessionState.SignedIn>(authRepo.observeSession().first())
            assertEquals("a@b.c", signedIn.user.email)

            val registered = deviceRepo.ensureCurrentDeviceRegistered()
            assertEquals("d1", registered.id)
            deviceRepo.refreshDevices()
            assertEquals(listOf("d1"), deviceRepo.observeDevices().first().map { it.id })

            authRepo.logout()
            assertEquals(true, loggedOut)
            assertIs<SessionState.SignedOut>(authRepo.observeSession().first())
            assertEquals(emptyList(), deviceRepo.observeDevices().first())
        }

    @Test
    fun expiredAccessTokenRotatesViaSingleFlightRefresh() =
        runTest {
            var refreshCalls = 0
            val engine =
                MockEngine { req ->
                    val jsonHeaders = headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString())
                    when (req.url.encodedPath) {
                        "/v1/devices" -> {
                            if (req.headers[HttpHeaders.Authorization] == "Bearer acc-new") {
                                respond("""{"devices":[]}""", HttpStatusCode.OK, jsonHeaders)
                            } else {
                                respond(
                                    """{"error":{"code":"invalid_token","message":"expired"}}""",
                                    HttpStatusCode.Unauthorized,
                                    jsonHeaders,
                                )
                            }
                        }

                        "/v1/auth/refresh" -> {
                            refreshCalls++
                            respond(
                                """{"access_token":"acc-new","token_type":"Bearer","expires_in":600,""" +
                                    """"refresh_token":"ref-2","user":{"id":"u1","email":"a@b.c","email_verified":true,"locale":"en"}}""",
                                HttpStatusCode.OK,
                                jsonHeaders,
                            )
                        }

                        else -> {
                            respond("{}", HttpStatusCode.NotFound, jsonHeaders)
                        }
                    }
                }

            val store =
                InMemorySessionStore(
                    PersistedSession(
                        accessToken = "acc-old",
                        refreshToken = "ref-1",
                        userId = "u1",
                        userEmail = "a@b.c",
                        userEmailVerified = true,
                    ),
                )
            val api = AnkiApiClient(createAnkiHttpClient(engine))
            val authRepo = DefaultAuthRepository(api, store, deviceCache)
            val deviceRepo = DefaultDeviceRepository(api, authRepo, store, deviceCache, { "PC" }, { DevicePlatform.Linux })

            deviceRepo.refreshDevices()
            assertEquals(1, refreshCalls)
            assertEquals("acc-new", store.load().accessToken)
            assertEquals("ref-2", store.load().refreshToken)
        }

    @Test
    fun localInvalidationClearsAccountAndDeviceWithoutLoggingOutAReplacementRemotely() =
        runTest {
            val store =
                InMemorySessionStore(
                    PersistedSession(
                        serverUrl = "http://configured-server",
                        accessToken = "access",
                        refreshToken = "refresh",
                        userId = "account",
                        userEmail = "a@b.c",
                        currentDeviceId = "revoked-device",
                        deviceSeedBase64 = "device-seed",
                        userLocale = "zh-CN",
                    ),
                )
            val engine = MockEngine { error("Local invalidation must not call offline/logout endpoints") }
            val http = createAnkiHttpClient(engine)
            try {
                val repo = DefaultAuthRepository(AnkiApiClient(http), store, deviceCache)
                repo.invalidateLocalSession()
                assertIs<SessionState.SignedOut>(repo.observeSession().first())
                assertEquals(null, store.load().accessToken)
                assertEquals(null, store.load().refreshToken)
                assertEquals(null, store.load().currentDeviceId)
                assertEquals("http://configured-server", store.load().serverUrl)
                assertEquals("zh-CN", store.load().userLocale)
                assertEquals("device-seed", store.load().deviceSeedBase64)
            } finally {
                http.close()
            }
        }

    @Test
    fun localInvalidationWaitsForAnInflightRefreshSoItCannotRestoreRevokedAuthentication() =
        runBlocking {
            val started = CompletableDeferred<Unit>()
            val release = CompletableDeferred<Unit>()
            val engine =
                MockEngine {
                    started.complete(Unit)
                    release.await()
                    respond(
                        """{"access_token":"new","token_type":"Bearer","expires_in":600,"refresh_token":"new-refresh",""" +
                            """"user":{"id":"u1","email":"a@b.c","email_verified":true,"locale":"en"}}""",
                        HttpStatusCode.OK,
                        headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                    )
                }
            val store =
                InMemorySessionStore(PersistedSession(accessToken = "old", refreshToken = "refresh", userId = "u1", userEmail = "a@b.c"))
            val http = createAnkiHttpClient(engine)
            try {
                val repo = DefaultAuthRepository(AnkiApiClient(http), store, deviceCache)
                val refresh = async { repo.tokenForSession("old") }
                started.await()
                val invalidation = async { repo.invalidateLocalSession() }
                val clearedBeforeRefresh =
                    withTimeoutOrNull(200) {
                        invalidation.await()
                        true
                    } ?: false
                release.complete(Unit)
                refresh.await()
                invalidation.await()
                assertFalse(clearedBeforeRefresh, "Invalidation must serialize after an already running refresh")
                assertIs<SessionState.SignedOut>(repo.observeSession().first())
                assertEquals(null, store.load().refreshToken)
            } finally {
                release.complete(Unit)
                http.close()
            }
        }

    @Test
    fun unverifiedLoginSetsVerificationPendingState() =
        runTest {
            val engine =
                MockEngine {
                    respond(
                        """{"error":{"code":"email_not_verified","message":"verify email"}}""",
                        HttpStatusCode.Forbidden,
                        headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                    )
                }
            val store = InMemorySessionStore()
            val authRepo = DefaultAuthRepository(AnkiApiClient(createAnkiHttpClient(engine)), store, deviceCache)

            val ex = assertFailsWith<AnkiException> { authRepo.login("pending@example.com", "password123") }
            assertIs<AnkiError.EmailNotVerified>(ex.error)
            val pending = assertIs<SessionState.VerificationPending>(authRepo.observeSession().first())
            assertEquals("pending@example.com", pending.email)
        }

    @Test
    fun alreadyRegisteredEmailThrowsTypedErrorAndStaysSignedOut() =
        runTest {
            val engine =
                MockEngine {
                    respond(
                        """{"error":{"code":"email_already_registered","message":"this email address is already registered"}}""",
                        HttpStatusCode.Conflict,
                        headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                    )
                }
            val store = InMemorySessionStore()
            val authRepo = DefaultAuthRepository(AnkiApiClient(createAnkiHttpClient(engine)), store, deviceCache)

            val ex = assertFailsWith<AnkiException> { authRepo.register("existing@example.com", "password123", "zh-CN") }
            assertEquals(AnkiError.EmailAlreadyRegistered, ex.error)
            assertIs<SessionState.SignedOut>(authRepo.observeSession().first())
        }

    @Test
    fun sliderCaptchaChallengeVerifyAndErrors() =
        runTest {
            var stage = 0
            val engine =
                MockEngine { req ->
                    when (req.url.encodedPath) {
                        "/v1/captcha/challenge" -> {
                            respond(
                                """{"challenge_id":"ch-1","width":300,"height":150,"piece_size":48,"y":36,"bg_png":"AA==","piece_png":"AQ==","expires_in":120}""",
                                HttpStatusCode.OK,
                                headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                            )
                        }

                        "/v1/captcha/verify" -> {
                            if (stage == 0) {
                                stage = 1
                                respond(
                                    """{"captcha_token":"tok-1","expires_in":180}""",
                                    HttpStatusCode.OK,
                                    headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                                )
                            } else {
                                respond(
                                    """{"error":{"code":"captcha_failed","message":"failed"}}""",
                                    HttpStatusCode.BadRequest,
                                    headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                                )
                            }
                        }

                        else -> {
                            respond(
                                """{"error":{"code":"captcha_required","message":"required"}}""",
                                HttpStatusCode.BadRequest,
                                headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                            )
                        }
                    }
                }
            val store = InMemorySessionStore()
            val authRepo = DefaultAuthRepository(AnkiApiClient(createAnkiHttpClient(engine)), store, deviceCache)

            val ch = authRepo.requestSliderCaptcha("register")
            assertEquals("ch-1", ch.challengeId)
            assertEquals(36, ch.y)
            val token =
                authRepo.verifySliderCaptcha(
                    io.github.ankidesk.domain.auth.SliderCaptchaAnswer(
                        challengeId = ch.challengeId,
                        x = 120,
                        durationMs = 450,
                        trail = listOf(io.github.ankidesk.domain.auth.SliderTrailPoint(0, 0, 0)),
                    ),
                )
            assertEquals("tok-1", token)

            val failEx =
                assertFailsWith<AnkiException> {
                    authRepo.verifySliderCaptcha(
                        io.github.ankidesk.domain.auth.SliderCaptchaAnswer(
                            challengeId = "ch-1",
                            x = 10,
                            durationMs = 450,
                            trail = emptyList(),
                        ),
                    )
                }
            assertEquals(AnkiError.CaptchaFailed, failEx.error)

            val reqEx = assertFailsWith<AnkiException> { authRepo.register("new@example.com", "password123", "zh-CN") }
            assertEquals(AnkiError.CaptchaRequired, reqEx.error)
        }
}
