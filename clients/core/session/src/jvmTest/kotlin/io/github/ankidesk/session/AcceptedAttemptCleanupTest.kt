package io.github.ankidesk.session

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.WebRtcEngine
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull
import kotlin.test.assertNull

@OptIn(ExperimentalCoroutinesApi::class)
class AcceptedAttemptCleanupTest {
    @Test
    fun deadlineMustEndAnAcceptedRecoveryAttemptOnTheHost() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            val delegate = mesh.engine(false)
            val ctrlEngine =
                object : WebRtcEngine {
                    var count = 0

                    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection {
                        val peer = delegate.createPeerConnection(iceServers, forceRelay)
                        if (++count == 1) return peer
                        return object : AnkiPeerConnection by peer {
                            override suspend fun createOffer(): String = awaitCancellation()
                        }
                    }
                }
            val ctrl = DefaultRemoteSessionManager(bus.forController(), ctrlEngine, RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            ctrl.connect("host-1", "Windows", "secret99", false)
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
            mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            advanceTimeBy(1_000)
            runCurrent()
            assertNotNull(host.hostStatus.value.activeSessionId, "Host accepted recovery request")
            advanceTimeBy(29_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Failed, ctrl.sessionState.value.phase)
            assertNull(host.hostStatus.value.activeSessionId, "Recovery deadline must release the accepted host session")
            ctrl.disconnect()
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
        }

    @Test
    fun disconnectAwaitsTheBoundedCleanupAlreadyStartedByTheDeadline() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            val delegate = mesh.engine(false)
            val engine =
                object : WebRtcEngine {
                    var count = 0

                    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection {
                        val peer = delegate.createPeerConnection(iceServers, forceRelay)
                        if (++count == 1) return peer
                        return object : AnkiPeerConnection by peer {
                            override suspend fun createOffer(): String = awaitCancellation()
                        }
                    }
                }
            val ctrl = DefaultRemoteSessionManager(bus.forController(), engine, RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            ctrl.connect("host-1", "Windows", "secret99", false)
            runCurrent()
            bus.controllerEndDelayMs = 400
            mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            advanceTimeBy(2_000)
            runCurrent()
            assertNotNull(host.hostStatus.value.activeSessionId)
            advanceTimeBy(28_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Failed, ctrl.sessionState.value.phase)
            ctrl.disconnect()
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId, "Disconnect must join outstanding signaling cleanup")
            assertEquals(RemoteSessionPhase.Idle, ctrl.sessionState.value.phase)
        }

    @Test
    fun delayedCleanupEventCannotTerminateAHealthyReplacementSession() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), RecordingHostAdapter(), { "host-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            ctrl.connect("host-1", "Windows", "secret99", false)
            runCurrent()
            val oldId = ctrl.sessionState.value.sessionId!!
            mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            advanceTimeBy(1_000)
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
            val replacementId = ctrl.sessionState.value.sessionId!!
            bus.ctrlEvents.emit(SignalingEvent.SessionEnded(oldId, SignalingEndReason.PeerClosed))
            runCurrent()
            assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
            assertEquals(replacementId, host.hostStatus.value.activeSessionId)
            ctrl.disconnect()
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
        }
}
