package io.github.ankidesk.data

import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class ServerDefaultTest {
    @Test
    fun defaultOnlyAppliesToNewSessions() {
        val context = RuntimeEnvironment.getApplication()
        val store = AndroidSessionStore(context)
        assertEquals(DEFAULT_SERVER_URL, store.loadForStartup().serverUrl)
        store.save(PersistedSession(serverUrl = "http://192.0.2.18:8080/", currentDeviceId = "phone", deviceSeedBase64 = "seed", userId = "user"))
        val expected = store.load()
        assertEquals("phone", expected.currentDeviceId)
        assertEquals(expected, store.loadForStartup())
        assertEquals(expected, AndroidSessionStore(context).load())
    }

    @Test
    fun customEndpointsAndExplicitLanSelectionArePreserved() {
        for (session in listOf(
            PersistedSession(serverUrl = "https://example.test/desk"),
            PersistedSession(serverUrl = "http://192.0.2.18:8080", serverExplicitlySelected = true),
        )) {
        assertEquals(session, InMemorySessionStore(session).loadForStartup())
        }
    }
}
