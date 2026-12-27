package io.github.ankidesk.signaling

import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.InMemorySessionStore
import io.github.ankidesk.data.PersistedSession
import io.github.ankidesk.database.createTestDatabase
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.proto.signal.v1.KickReason
import io.ktor.client.engine.mock.MockEngine
import io.ktor.client.engine.mock.respond
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.HttpStatusCode
import io.ktor.http.headersOf
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class StaleKickOwnershipTest {
    @Test
    fun oldSocketKickCannotRelatchAReplacementOrAReauthenticatedAccount() =
        runBlocking {
            for (userId in listOf("a", "b")) {
                val fixture = AuthenticationFixture(userId)
                val entered = CompletableDeferred<Unit>()
                val release = CompletableDeferred<Unit>()
                val completed = CompletableDeferred<Unit>()
                val harness =
                    KickHarness(
                        KickReason.KICK_REASON_DEVICE_REVOKED,
                        onTerminalKick = { epoch, isCurrent ->
                            withContext(NonCancellable) {
                                entered.complete(Unit)
                                release.await()
                                assertFalse(fixture.container.invalidateLocalSession(epoch, isCurrent))
                                completed.complete(Unit)
                            }
                        },
                        authenticationEpoch = { fixture.container.currentAuthenticationEpoch },
                    )
                try {
                    harness.service.start()
                    withTimeout(3_000) { harness.service.connected.first { it } }
                    harness.service.sendConnectRequest("old-account-session", "host")
                    withTimeout(3_000) { entered.await() }
                    fixture.container.authRepository.login("$userId@example.com", "password")
                    harness.service.stop()
                    harness.service.onAccountAuthenticated()
                    harness.service.start()
                    withTimeout(3_000) { harness.service.connected.first { it } }
                    harness.controller.setAccessPassword("new-host-password")
                    harness.controller.setHostingEnabled(true)
                    release.complete(Unit)
                    withTimeout(3_000) { completed.await() }
                    assertEquals(null, withTimeoutOrNull(200) { harness.service.connected.first { !it } })
                    assertEquals("new-access", fixture.store.load().accessToken)
                    assertEquals(null, harness.service.terminalKick.value)
                    assertTrue(harness.controller.hostStatus.value.hostingEnabled)
                    assertTrue(harness.controller.hostStatus.value.hasAccessPassword)
                } finally {
                    release.complete(Unit)
                    harness.close()
                    fixture.close()
                }
            }
        }

    @Test
    fun anOldOwnershipCannotPublishAKickAfterStopOrAuthenticationChanges() {
        var epoch = 0L
        val authority = SignalingAuthority { epoch }
        val old = authority.capture()
        authority.stop()
        assertFalse(authority.kick(old, SignalingKickReason.Replaced))
        val current = authority.capture()
        assertTrue(authority.kick(current, SignalingKickReason.DeviceRevoked))
        epoch++
        assertEquals(null, authority.terminalKick.value)
        authority.authenticated()
        assertFalse(authority.kick(current, SignalingKickReason.DeviceRevoked))
        assertEquals(null, authority.terminalKick.value)
    }
}

private class AuthenticationFixture(userId: String) {
    private val root = Files.createTempDirectory("ankidesk-stale-kick").toFile()
    private val database = createTestDatabase(root.resolve("session.db"))
    val store =
        InMemorySessionStore(
            PersistedSession(accessToken = "old-access", refreshToken = "old-refresh", userId = "a", userEmail = "a@example.com"),
        )
    val container =
        AnkiDataContainer(
            database,
            store,
            engine =
                MockEngine {
                    respond(
                        """{"access_token":"new-access","token_type":"Bearer","expires_in":600,"refresh_token":"new-refresh",""" +
                            """"user":{"id":"$userId","email":"$userId@example.com","email_verified":true,"locale":"en"}}""",
                        HttpStatusCode.OK,
                        headersOf(HttpHeaders.ContentType, ContentType.Application.Json.toString()),
                    )
                },
        )

    fun close() {
        container.close()
        database.close()
        root.deleteRecursively()
    }
}
