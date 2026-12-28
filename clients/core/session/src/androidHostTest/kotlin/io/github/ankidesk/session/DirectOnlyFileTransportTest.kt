package io.github.ankidesk.session

import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.WebRtcEngine
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertTrue

class DirectOnlyFileTransportTest {
    private val unusedEngine = object : WebRtcEngine {
        override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
            error("A rejected file route must never create a peer")
    }

    @Test fun proxyNeverSendsAFileRequestOrFallsBackToADirectConnection() = runTest {
        val routes = mutableListOf<TransferRoute>()
        val files = FileTransport(FakeSignalingBus().forController(), unusedEngine, { "self" }, proxyActive = { true })
        assertFailsWith<TransferInterrupted> { files.send("peer", routes::add) { error("Unexpected data") } }
        assertTrue(routes.isEmpty())
    }

    @Test fun directFailureCannotRetryWithTurnEvenAgainstLegacyServer() = runTest {
        val bus = FakeSignalingBus()
        val routes = mutableListOf<Int>()
        val signal = object : SignalingService by bus.forController() {
            override suspend fun requestFileTransfer(sessionId: String, targetDeviceId: String, route: Int) {
                routes += route
                bus.ctrlEvents.emit(SignalingEvent.SessionEnded(sessionId, SignalingEndReason.Timeout))
            }
        }
        val files = FileTransport(signal, unusedEngine, { "self" })
        assertFailsWith<TransferInterrupted> { files.send("peer", {}) { error("Unexpected data") } }
        assertEquals(listOf(1), routes)
    }

    @Test fun rejectsRelayInvitesAndProxyDirectInvitesBeforePeerCreation() = runTest {
        for ((route, proxy) in listOf(2 to false, 3 to false, 1 to true)) {
            var declined = false
            val signal = object : SignalingService by FakeSignalingBus().forController() {
                override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) {
                    declined = !accepted && rejectReason == SignalingRejectReason.Declined
                }
            }
            val files = FileTransport(signal, unusedEngine, { "self" }, { proxy })
            assertFailsWith<TransferInterrupted> {
                files.receive(SignalingEvent.IncomingConnect("session", "peer", route)) { error("Unexpected data") }
            }
            assertTrue(declined)
        }
    }
}
