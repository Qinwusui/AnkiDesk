package io.github.ankidesk.session

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.webrtc.PeerConnectionStatus
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotEquals
import kotlin.test.assertTrue

@OptIn(ExperimentalCoroutinesApi::class)
class SessionRecoveryTest {
    @Test
    fun disconnectedFailedAndClosedPeersRecoverAfterAnEstablishedSession() {
        for (status in listOf(PeerConnectionStatus.Disconnected, PeerConnectionStatus.Failed, PeerConnectionStatus.Closed)) {
            runTest {
                val harness = establishedSession()
                val oldPeer = harness.mesh.ctrlPc!!
                val oldSession = harness.controller.sessionState.value.sessionId
                oldPeer.emitStatus(status)
                runCurrent()
                assertEquals("Reconnecting", harness.controller.sessionState.value.phase.name)
                assertEquals(1, oldPeer.closeCount)
                advanceTimeBy(1_000)
                runCurrent()
                assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
                assertNotEquals(oldSession, harness.controller.sessionState.value.sessionId)
                assertEquals(2, harness.bus.connectRequests)
            }
        }
    }

    @Test
    fun recoveryDeadlineIncludesAHangingHandshakeAndStopsExactlyAtThirtySeconds() =
        runTest {
            val harness = establishedSession()
            harness.bus.dropConnectRequests = true
            harness.mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            advanceTimeBy(29_999)
            runCurrent()
            assertEquals("Reconnecting", harness.controller.sessionState.value.phase.name)
            advanceTimeBy(1)
            runCurrent()
            assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
            val requestsAtDeadline = harness.bus.connectRequests
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(requestsAtDeadline, harness.bus.connectRequests)
        }

    @Test
    fun cancellingRecoveryLeavesNoRetryOrLateFailure() =
        runTest {
            val harness = establishedSession()
            harness.bus.dropConnectRequests = true
            val oldPeer = harness.mesh.ctrlPc!!
            oldPeer.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            harness.controller.disconnect()
            val requestsWhenCancelled = harness.bus.connectRequests
            oldPeer.emitStatus(PeerConnectionStatus.Failed)
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Idle, harness.controller.sessionState.value.phase)
            assertEquals(requestsWhenCancelled, harness.bus.connectRequests)
        }

    @Test
    fun explicitHostDisconnectAndAuthorizationFailuresAreTerminal() {
        for (reason in listOf(SignalingEndReason.PeerClosed, SignalingEndReason.NotAuthorized, SignalingEndReason.Rejected)) {
            runTest {
                val harness = establishedSession()
                val sessionId = harness.controller.sessionState.value.sessionId!!
                harness.bus.ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, reason))
                runCurrent()
                assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
                advanceTimeBy(60_000)
                runCurrent()
                assertEquals(1, harness.bus.connectRequests)
            }
        }
    }

    @Test
    fun deliberateHostCloseArrivingAfterTransportLossCancelsRecovery() =
        runTest {
            val harness = establishedSession()
            val sessionId = harness.controller.sessionState.value.sessionId!!
            harness.mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            assertEquals("Reconnecting", harness.controller.sessionState.value.phase.name)
            harness.bus.ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.PeerClosed))
            runCurrent()
            assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(1, harness.bus.connectRequests)
            assertEquals(false, harness.controller.sessionState.value.retryAvailable)
        }

    @Test
    fun remoteSignalingTransportLossIsRecoverable() =
        runTest {
            val harness = establishedSession()
            val sessionId = harness.controller.sessionState.value.sessionId!!
            harness.bus.ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.TargetOffline))
            runCurrent()
            assertEquals("Reconnecting", harness.controller.sessionState.value.phase.name)
            advanceTimeBy(1_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
        }

    @Test
    fun wrongPasswordAndTamperedFingerprintNeverStartRecovery() {
        for (tamper in listOf(false, true)) {
            runTest {
                val harness = sessionHarness(tamper)
                harness.controller.connect("host-1", "Win10", if (tamper) "secret99" else "wrong-pass", false)
                runCurrent()
                assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
                advanceTimeBy(60_000)
                runCurrent()
                assertEquals(1, harness.bus.connectRequests)
            }
        }
    }

    @Test
    fun newConnectionCannotBeOverwrittenByOldPeerCallbacksOrRecoveryDeadline() =
        runTest {
            val harness = establishedSession()
            val oldPeer = harness.mesh.ctrlPc!!
            oldPeer.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            harness.controller.connect("host-1", "Replacement", "secret99", false)
            runCurrent()
            val currentSessionId = harness.controller.sessionState.value.sessionId
            oldPeer.emitStatus(PeerConnectionStatus.Failed)
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
            assertEquals("Replacement", harness.controller.sessionState.value.peerDeviceName)
            assertEquals(currentSessionId, harness.controller.sessionState.value.sessionId)
            assertEquals(0, harness.mesh.ctrlPc!!.closeCount)
        }

    @Test
    fun immediateSignalingReplyIsNotLostOnANonReplayingFlow() =
        runTest {
            val harness = sessionHarness(replay = 0)
            harness.controller.connect("host-1", "Win10", "secret99", false)
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
        }

    @Test
    fun manualRetryWorksAfterRecoveryTimeoutButNotAfterAuthorizationFailure() =
        runTest {
            val harness = establishedSession()
            harness.bus.dropConnectRequests = true
            harness.mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            advanceTimeBy(30_000)
            runCurrent()
            assertTrue(harness.controller.sessionState.value.retryAvailable)
            harness.bus.dropConnectRequests = false
            harness.controller.retry()
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
            val id = harness.controller.sessionState.value.sessionId!!
            harness.bus.ctrlEvents.emit(SignalingEvent.SessionEnded(id, SignalingEndReason.NotAuthorized))
            runCurrent()
            val requestCount = harness.bus.connectRequests
            harness.controller.retry()
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(requestCount, harness.bus.connectRequests)
            assertEquals(false, harness.controller.sessionState.value.retryAvailable)
        }

    @Test
    fun lostSignalingConnectionStartsBoundedRecoveryAfterActive() =
        runTest {
            val harness = establishedSession()
            harness.bus.controllerConnected.value = false
            runCurrent()
            assertEquals("Reconnecting", harness.controller.sessionState.value.phase.name)
            advanceTimeBy(30_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
        }
}

@OptIn(ExperimentalCoroutinesApi::class)
private suspend fun TestScope.establishedSession(): RecoveryHarness {
    val harness = sessionHarness()
    harness.controller.connect("host-1", "Win10", "secret99", false)
    runCurrent()
    assertEquals(RemoteSessionPhase.Active, harness.controller.sessionState.value.phase)
    assertTrue(harness.mesh.hostAttachedVideo)
    return harness
}

private fun TestScope.sessionHarness(tamper: Boolean = false, replay: Int = 16): RecoveryHarness {
    val bus = FakeSignalingBus(tamper, replay)
    val mesh = FakeWebRtcPair()
    val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
    host.setAccessPassword("secret99")
    host.setHostingEnabled(true)
    val controller =
        DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
    return RecoveryHarness(bus, mesh, controller)
}

private data class RecoveryHarness(val bus: FakeSignalingBus, val mesh: FakeWebRtcPair, val controller: DefaultRemoteSessionManager)

@OptIn(ExperimentalCoroutinesApi::class)
class SessionTerminalKickTest {
    @Test
    fun terminalKickClearsCredentialsEvenAfterRecoveryHasAlreadyTimedOut() =
        runTest {
            val harness = establishedSession()
            harness.bus.dropConnectRequests = true
            harness.mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            advanceTimeBy(30_000)
            runCurrent()
            assertTrue(harness.controller.sessionState.value.retryAvailable)
            harness.bus.controllerTerminalKick.value = SignalingKickReason.DeviceRevoked
            runCurrent()
            assertEquals(false, harness.controller.sessionState.value.retryAvailable)
            val requests = harness.bus.connectRequests
            harness.controller.retry()
            harness.controller.connect("host-1", "Win10", "secret99", false)
            advanceTimeBy(30_000)
            runCurrent()
            assertEquals(requests, harness.bus.connectRequests)
            assertEquals(RemoteSessionPhase.Failed, harness.controller.sessionState.value.phase)
        }
}
