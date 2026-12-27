package io.github.ankidesk.ui.app

import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.InMemorySessionStore
import io.github.ankidesk.data.PersistedSession
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.database.createTestDatabase
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.feature.devices.DevicesIntent
import io.github.ankidesk.feature.devices.DevicesStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.net.URI
import java.net.http.HttpClient
import java.net.http.HttpRequest
import java.net.http.HttpResponse
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertIs
import kotlin.test.assertTrue

private const val HTTP_UNAUTHORIZED = 401
private const val POLL_ATTEMPTS = 25
private const val POLL_DELAY_MS = 250L

private data class ClientHarness(val db: AnkiDatabase, val graph: AnkiAppGraph) {
    fun close() {
        graph.close()
        db.close()
    }
}

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class LiveServerE2ETest {
    @Test
    fun endToEndAuthDeviceIsolationAndLogoutAgainstDeployedServer() =
        runBlocking {
            val serverUrl = liveServerUrl()
            AndroidAppContext.init(org.robolectric.RuntimeEnvironment.getApplication())
            val logCommand = requireLiveVariable("ANKIDESK_E2E_LOG_CMD")
            assertUnauthenticatedEndpointsRejected(serverUrl)

            val rootDir = File(System.getProperty("java.io.tmpdir"), "ankidesk-e2e-${System.nanoTime()}")
            val clientA = createClientHarness(rootDir, "a", serverUrl, "E2E-Mac-A", DevicePlatform.MacOs)
            val clientB = createClientHarness(rootDir, "b", serverUrl, "E2E-Win-B", DevicePlatform.Windows)
            val storeScope = CoroutineScope(coroutineContext + SupervisorJob())

            try {
                val nonce = System.nanoTime()
                val emailA = "e2e-a-$nonce@example.com"
                val emailB = "e2e-b-$nonce@example.com"
                val pass = "AnkiDeskE2E123!"

                clientA.graph.registerAccount(emailA, pass, "en")
                val userA = clientA.graph.verifyEmail(emailA, fetchVerificationCode(logCommand, emailA))
                val storeA = startDeviceStore(clientA.graph, userA, storeScope)
                waitUntil {
                    storeA.state.value.devices
                        .any { it.name == "E2E-Mac-A" && it.online }
                }
                val devA =
                    storeA.state.value.devices
                        .single { it.name == "E2E-Mac-A" }
                assertEquals(listOf(devA.id), DeviceCache(clientA.db).observe().first().map { it.id })

                clientB.graph.registerAccount(emailB, pass, "zh-CN")
                val userB = clientB.graph.verifyEmail(emailB, fetchVerificationCode(logCommand, emailB))
                val storeB = startDeviceStore(clientB.graph, userB, storeScope)
                waitUntil {
                    storeB.state.value.devices
                        .any { it.name == "E2E-Win-B" && it.online }
                }
                assertEquals(
                    listOf("E2E-Win-B"),
                    storeB.state.value.devices
                        .map { it.name },
                )

                val crossEx = assertFailsWith<AnkiException> { clientB.graph.revokeDevice(devA.id) }
                assertEquals(AnkiError.DeviceNotFound, crossEx.error)

                storeA.dispatch(DevicesIntent.SignOut)
                waitUntil { clientA.graph.observeSession().first() is SessionState.SignedOut }
                assertIs<SessionState.SignedOut>(clientA.graph.observeSession().first())
                assertEquals(emptyList(), DeviceCache(clientA.db).observe().first())

                clientA.graph.login(emailA, pass)
                clientA.graph.refreshDevices()
                val afterLogout =
                    clientA.graph
                        .observeDevices()
                        .first()
                        .single { it.id == devA.id }
                assertFalse(afterLogout.online)
            } finally {
                storeScope.cancel()
                clientA.close()
                clientB.close()
                rootDir.deleteRecursively()
            }
        }

    private fun assertUnauthenticatedEndpointsRejected(serverUrl: String) {
        val http = HttpClient.newHttpClient()
        val unauthGet =
            http.send(
                HttpRequest.newBuilder(URI.create("$serverUrl/v1/devices")).GET().build(),
                HttpResponse.BodyHandlers.ofString(),
            )
        assertEquals(HTTP_UNAUTHORIZED, unauthGet.statusCode())

        val unauthPost =
            http.send(
                HttpRequest
                    .newBuilder(URI.create("$serverUrl/v1/devices"))
                    .header("Content-Type", "application/json")
                    .POST(HttpRequest.BodyPublishers.ofString("""{"name":"x","platform":"macos","public_key":"AA=="}"""))
                    .build(),
                HttpResponse.BodyHandlers.ofString(),
            )
        assertEquals(HTTP_UNAUTHORIZED, unauthPost.statusCode())
    }

    private fun createClientHarness(
        rootDir: File,
        slot: String,
        serverUrl: String,
        deviceName: String,
        platform: DevicePlatform,
    ): ClientHarness {
        val db = createTestDatabase(File(rootDir, "$slot/ankidesk.db"))
        val store = InMemorySessionStore(PersistedSession(serverUrl = serverUrl))
        val container = AnkiDataContainer(db, store, deviceNameProvider = { deviceName }, platformProvider = { platform })
        return ClientHarness(db, createAnkiAppGraph(container))
    }

    private fun startDeviceStore(graph: AnkiAppGraph, user: AccountUser, scope: CoroutineScope): DevicesStore =
        DevicesStore(
            user = user,
            initialCurrentDeviceId = null,
            observeDevices = graph.observeDevices,
            ensureCurrentDevice = graph.ensureCurrentDevice,
            refreshDevices = graph.refreshDevices,
            heartbeatDevice = graph.heartbeatDevice,
            revokeDevice = graph.revokeDevice,
            logout = graph.logout,
            heartbeatIntervalMs = 0L,
            scope = scope,
        ).also { it.dispatch(DevicesIntent.Start) }

    private suspend fun waitUntil(predicate: suspend () -> Boolean) {
        repeat(POLL_ATTEMPTS) {
            if (predicate()) return
            delay(POLL_DELAY_MS)
        }
        assertTrue(predicate(), "Condition did not become true within timeout")
    }

    private suspend fun fetchVerificationCode(logCommand: String, email: String): String {
        val pattern = Regex("""(?:code is |验证码是 )(\d{6})""")
        repeat(POLL_ATTEMPTS) {
            val proc = ProcessBuilder("sh", "-c", logCommand).redirectErrorStream(true).start()
            val lines = proc.inputStream.bufferedReader().readLines()
            proc.waitFor()
            val matchLine = lines.lastOrNull { it.contains(email) }
            val code = matchLine?.let { pattern.find(it)?.groupValues?.get(1) }
            if (code != null) return code
            delay(POLL_DELAY_MS)
        }
        error("Test verification code not received")
    }
}
