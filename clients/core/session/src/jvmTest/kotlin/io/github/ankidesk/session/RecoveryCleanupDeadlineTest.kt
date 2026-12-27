package io.github.ankidesk.session

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.WebRtcEngine
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalCoroutinesApi::class)
class RecoveryCleanupDeadlineTest {
    @Test
    fun deadlineStillFailsWhileAttemptCleanupIsInProgress() =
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
            assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
            mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Disconnected)
            runCurrent()
            advanceTimeBy(1_000)
            runCurrent()
            advanceTimeBy(28_900)
            runCurrent()
            bus.controllerEndDelayMs = 400
            mesh.ctrlPc!!.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            advanceTimeBy(100)
            runCurrent()
            assertEquals(
                RemoteSessionPhase.Failed,
                ctrl.sessionState.value.phase,
                "The 30 second recovery budget must include signaling cleanup",
            )
        }
}
