package io.github.ankidesk.data

import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertEquals

class ServerDefaultTest {
    @Test
    fun defaultOnlyAppliesToNewSessions() {
        val folder = Files.createTempDirectory("server-default").toFile()
        try {
            val file = folder.resolve("session.json")
            val store = JvmFileSessionStore(file)
            assertEquals(DEFAULT_SERVER_URL, store.loadForStartup().serverUrl)
            file.writeText(
                """{"serverUrl":"http://192.0.2.18:8080/","currentDeviceId":"phone","deviceSeedBase64":"seed","userId":"user"}""",
            )
            val expected = store.load()
            assertEquals("phone", expected.currentDeviceId)
            assertEquals(expected, store.loadForStartup())
            assertEquals(expected, JvmFileSessionStore(file).load())
        } finally {
            folder.deleteRecursively()
        }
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
