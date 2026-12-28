package io.github.ankidesk.session

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import io.github.ankidesk.domain.session.*
import io.github.ankidesk.webrtc.PeerConnectionStatus
import kotlin.test.*
import kotlin.time.Clock

@RunWith(RobolectricTestRunner::class)
@Config(manifest = Config.NONE, sdk = [35])
@OptIn(ExperimentalCoroutinesApi::class)
class RelaySessionTest {
    private fun grant(session: String, sequence: Long = 1, state: RelayState = RelayState.Granted, ice: Boolean = true) = RelayUpdate(
        session, sequence, "grant-$session", state, Clock.System.now().toEpochMilliseconds() + 60_000, 60_000,
        if (ice) listOf(IceServerConfig(listOf("turns:relay.test:443"), "temporary-user", "temporary-secret")) else emptyList(),
        5_000_000,
    )

    @Test fun directIceFailureStartsExactlyOneFreshRelaySessionAndForcesBothPeers() = runTest {
        val bus = FakeSignalingBus().also { it.canRequestRelay = true; it.relayGrantProvider = ::grantForSession }
        val mesh = FakeWebRtcPair(holdMouseChannels = true)
        val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
        host.setAccessPassword("secret99")
        host.setHostingEnabled(true)
        val ctrl = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
        ctrl.connect("host-1", "Host", "secret99", false)
        runCurrent()
        val directSession = ctrl.sessionState.value.sessionId
        assertFalse(mesh.createdPeers.any { it.second })
        mesh.holdMouseChannels = false
        mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
        runCurrent()
        advanceTimeBy(1_000)
        runCurrent()
        assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
        assertNotEquals(directSession, ctrl.sessionState.value.sessionId)
        assertEquals(listOf(false, true), bus.preferRelayRequests.map { it.second })
        assertTrue(mesh.createdPeers.takeLast(2).all { it.second })
        assertTrue(ctrl.sessionState.value.usingRelay)
        assertEquals(RelayStatus.Active, ctrl.sessionState.value.relayStatus)
        assertTrue(host.hostStatus.value.usingRelay)
        advanceTimeBy(20_000)
        runCurrent()
        assertEquals(RelayAction.Renew, bus.relayRequests.single().second)
        assertEquals(2L, bus.relayRequests.single().first)
        ctrl.disconnect()
        runCurrent()
        assertEquals(RelayAction.Release, bus.relayRequests.last().second)
        assertEquals(2, bus.connectRequests)
    }

    private fun grantForSession(session: String) = grant(session)

    @Test fun directIceTimeoutRetriesOnceThenDenialIsTerminalAndClear() = runTest {
        val bus = FakeSignalingBus().also { it.canRequestRelay = true; it.denyRelay = true }
        val mesh = FakeWebRtcPair(holdMouseChannels = true)
        val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
        host.setAccessPassword("secret99")
        host.setHostingEnabled(true)
        val ctrl = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
        ctrl.connect("host-1", "Host", "secret99", false)
        runCurrent()
        advanceTimeBy(26_000)
        runCurrent()
        assertEquals(RemoteSessionPhase.Failed, ctrl.sessionState.value.phase)
        assertEquals(RelayStatus.Denied, ctrl.sessionState.value.relayStatus)
        assertFalse(ctrl.sessionState.value.retryAvailable)
        assertTrue(ctrl.sessionState.value.errorMessage.orEmpty().contains("Relay access denied"))
        assertEquals(listOf(false, true), bus.preferRelayRequests.map { it.second })
        advanceTimeBy(60_000)
        runCurrent()
        assertEquals(2, bus.connectRequests)
    }

    @Test fun forcedRelayStartsWithPreferenceAndStopReleasesWithoutReacquiring() = runTest {
        val bus = FakeSignalingBus().also { it.canRequestRelay = true; it.relayGrantProvider = ::grantForSession }
        val mesh = FakeWebRtcPair()
        val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
        host.setAccessPassword("secret99")
        host.setHostingEnabled(true)
        val ctrl = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
        ctrl.connect("host-1", "Host", "secret99", true)
        runCurrent()
        assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
        assertEquals(listOf(true), bus.preferRelayRequests.map { it.second })
        val session = requireNotNull(ctrl.sessionState.value.sessionId)
        bus.ctrlEvents.emit(grant(session, state = RelayState.Stop, ice = false))
        bus.hostEvents.emit(grant(session, state = RelayState.Stop, ice = false))
        runCurrent()
        assertEquals(RemoteSessionPhase.Failed, ctrl.sessionState.value.phase)
        assertEquals(RelayStatus.Stopped, ctrl.sessionState.value.relayStatus)
        assertFalse(ctrl.sessionState.value.retryAvailable)
        assertTrue(bus.relayRequests.any { it.second == RelayAction.Release })
        advanceTimeBy(60_000)
        runCurrent()
        assertEquals(1, bus.connectRequests)
    }

    @Test fun passwordRejectionNeverTriggersRelayRetryEvenWhenAvailable() = runTest {
        val bus = FakeSignalingBus().also { it.canRequestRelay = true }
        val mesh = FakeWebRtcPair()
        val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
        host.setAccessPassword("secret99")
        host.setHostingEnabled(true)
        val ctrl = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
        ctrl.connect("host-1", "Host", "wrong-password", false)
        runCurrent()
        assertEquals(RemoteSessionPhase.Failed, ctrl.sessionState.value.phase)
        assertEquals(listOf(false), bus.preferRelayRequests.map { it.second })
        assertTrue(bus.relayRequests.isEmpty())
    }

    @Test fun rotationReconfiguresBothPeersAndRenegotiatesOnAuthenticatedChannel() = runTest {
        val bus = FakeSignalingBus().also { it.canRequestRelay = true; it.relayGrantProvider = ::grantForSession }
        val mesh = FakeWebRtcPair()
        val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
        host.setAccessPassword("secret99")
        host.setHostingEnabled(true)
        val ctrl = DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
        ctrl.connect("host-1", "Host", "secret99", true)
        runCurrent()
        advanceTimeBy(20_000)
        runCurrent()
        val session = requireNotNull(ctrl.sessionState.value.sessionId)
        bus.hostEvents.emit(grant(session, sequence = 2))
        bus.ctrlEvents.emit(grant(session, sequence = 2))
        runCurrent()
        assertEquals(1, mesh.hostPc!!.rotations)
        assertEquals(1, mesh.ctrlPc!!.rotations)
        assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
        ctrl.disconnect()
    }
}
