package io.github.ankidesk.session

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.host.core.HostPlatformAdapter
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

class HostLifecycleOwnershipTest {
    @Test
    fun pausedOldKickCannotWipeReauthenticatedHostConfigurationOrDisconnectItsNewGuest() =
        runBlocking {
            val fixture = HostLifecycleFixture()
            try {
                fixture.host.setAccessPassword("old-password")
                fixture.host.setHostingEnabled(true)
                withTimeout(3_000) { fixture.host.hostStatus.first { it.hostingEnabled && it.hasAccessPassword } }
                fixture.controller.connect("host-1", "Old host", "old-password", false)
                withTimeout(3_000) { fixture.controller.sessionState.first { it.phase == RemoteSessionPhase.Active } }
                fixture.kick.value = SignalingKickReason.DeviceRevoked
                assertTrue(fixture.adapter.entered.await(3, TimeUnit.SECONDS))
                fixture.kick.value = null
                fixture.host.setAccessPassword("new-password")
                fixture.host.setHostingEnabled(true)
                fixture.controller.connect("host-1", "Replacement host", "new-password", false)
                fixture.adapter.release.countDown()
                val active =
                    withTimeoutOrNull(3_000) {
                        fixture.controller.sessionState.first {
                            it.phase == RemoteSessionPhase.Active &&
                                it.peerDeviceName == "Replacement host"
                        }
                    }
                assertNotNull(active, "The replacement password and enable operation must survive the old teardown")
                val ready =
                    withTimeoutOrNull(1_000) {
                        fixture.host.hostStatus.first {
                            it.hostingEnabled && it.hasAccessPassword && it.activeSessionId == active.sessionId
                        }
                    }
                assertNotNull(ready)
                assertNull(
                    withTimeoutOrNull(400) {
                        fixture.host.hostStatus.first { !it.hasAccessPassword || it.activeSessionId != active.sessionId }
                    },
                    "Old queued guest cleanup must not disconnect the replacement session",
                )
                val lastPrepare = fixture.adapter.operations.indexOfLast { it == "prepare" }
                assertTrue(lastPrepare > fixture.adapter.operations.indexOf("stop-end"))
            } finally {
                fixture.close()
            }
        }

    @Test
    fun explicitDisableClearsTheCurrentGuestBeforeItsNativeStopCompletes() =
        runBlocking {
            val fixture = HostLifecycleFixture()
            try {
                fixture.host.setAccessPassword("old-password")
                fixture.host.setHostingEnabled(true)
                withTimeout(3_000) { fixture.host.hostStatus.first { it.hostingEnabled } }
                fixture.controller.connect("host-1", "Host", "old-password", false)
                withTimeout(3_000) { fixture.controller.sessionState.first { it.phase == RemoteSessionPhase.Active } }
                fixture.host.setHostingEnabled(false)
                assertTrue(fixture.adapter.entered.await(3, TimeUnit.SECONDS))
                assertEquals(null, fixture.host.hostStatus.value.activeSessionId)
                assertEquals(false, fixture.host.hostStatus.value.hostingEnabled)
            } finally {
                fixture.close()
            }
        }
}

private class HostLifecycleFixture {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val bus = FakeSignalingBus()
    private val mesh = FakeWebRtcPair()
    val kick = MutableStateFlow<SignalingKickReason?>(null)
    val adapter = PausedLifecycleStop()
    private val hostSignaling =
        object : SignalingService by bus.forHost() {
            override val terminalKick = kick
        }
    val host = DefaultRemoteSessionManager(hostSignaling, mesh.engine(true), adapter, { "host-1" }, scope)
    val controller = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, scope)

    fun close() {
        adapter.release.countDown()
        scope.cancel()
    }
}

private class PausedLifecycleStop : HostPlatformAdapter {
    val entered = CountDownLatch(1)
    val release = CountDownLatch(1)
    val operations = CopyOnWriteArrayList<String>()
    private val once = AtomicBoolean(false)

    override fun capabilities(): PeerCapabilities = PeerCapabilities(screenCapture = true)

    override fun isScreenCaptureReady(): Boolean = true

    override fun isInputReady(): Boolean = true

    override fun prepareHost(): Boolean {
        operations += "prepare"
        return true
    }

    override fun stopHost() {
        operations += "stop-start"
        if (once.compareAndSet(false, true)) {
            entered.countDown()
            check(release.await(4, TimeUnit.SECONDS))
        }
        operations += "stop-end"
    }

    override fun injectInput(command: RemoteInputCommand) = Unit
}
