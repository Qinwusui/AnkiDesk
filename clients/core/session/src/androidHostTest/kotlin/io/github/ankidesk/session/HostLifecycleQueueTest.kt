package io.github.ankidesk.session

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalCoroutinesApi::class)
class HostLifecycleQueueTest {
    @Test
    fun cancellingHostScopeReleasesCallersWhoseCommandsAreStillQueued() =
        runTest {
            val hostScope = CoroutineScope(SupervisorJob() + StandardTestDispatcher(testScheduler))
            val queue = HostLifecycleQueue(hostScope) {}
            val blocker = CompletableDeferred<Unit>()
            queue.submit { blocker.await() }
            val waiting = async { queue.call { "unreachable" } }
            runCurrent()
            hostScope.cancel()
            val completed =
                withTimeoutOrNull(100) {
                    waiting.join()
                    true
                } ?: false
            waiting.cancel()
            assertEquals(true, completed, "Disposing the host must not strand callers behind cancelled native work")
        }
}
