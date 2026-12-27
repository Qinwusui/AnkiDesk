package io.github.ankidesk.ui.app

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertTrue

class GracefulShutdownTest {
    @Test fun shutdownAwaitsControllerAndNativeHostBeforeClosingSignaling() =
        runTest {
            val controller = CompletableDeferred<Unit>()
            val host = CompletableDeferred<Unit>()
            val events = mutableListOf<String>()
            val exit =
                async {
                    shutdownOwnedSessions({
                        controller.await()
                        events += "controller"
                    }, {
                        host.await()
                        events += "host"
                    }, { events += "close" })
                }
            testScheduler.runCurrent()
            assertTrue(events.isEmpty())
            controller.complete(Unit)
            testScheduler.runCurrent()
            assertEquals(listOf("controller"), events)
            host.complete(Unit)
            exit.await()
            assertEquals(listOf("controller", "host", "close"), events)
        }

    @Test fun controllerFailureStillStopsHostAndCloses() =
        runTest {
            val events = mutableListOf<String>()
            assertFailsWith<IllegalStateException> {
                shutdownOwnedSessions({ error("disconnect failed") }, { events += "host" }, { events += "close" })
            }
            assertEquals(listOf("host", "close"), events)
        }
}
