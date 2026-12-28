package io.github.ankidesk.signaling

import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.test.runTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import io.github.ankidesk.domain.session.RelayState as DomainRelayState
import io.github.ankidesk.domain.session.RelayUpdate as DomainRelayUpdate
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.proto.signal.v1.*
import kotlin.test.*

@RunWith(RobolectricTestRunner::class)
@Config(manifest = Config.NONE, sdk = [35])
class RelayWireTest {
    @Test fun secureReadyEmbedsInitialGrantAndPreservesRelaySequenceAndLimits() = runTest {
        val events = MutableSharedFlow<SignalingEvent>(replay = 8)
        val grant = RelayUpdate(
            session_id = "session", sequence = 1, grant_id = "grant", state = RelayState.RELAY_STATE_GRANTED,
            expires_unix_ms = 1234567, valid_for_ms = 60000, max_total_video_bps = 5000000,
            ice_servers = listOf(IceServer(listOf("turns:relay.test:443"), "short-lived", "secret")),
        )
        val message = ServerMessage(session_ready = SessionReady(session_id = "session", relay_grant = grant, can_request_relay = true))
        dispatchServerMessage(ServerMessage.ADAPTER.decode(ServerMessage.ADAPTER.encode(message)), { _, _ -> }, {}, events, true)
        val ready = events.replayCache.single() as SignalingEvent.SessionReady
        assertTrue(ready.canRequestRelay)
        val initial = assertNotNull(ready.relayGrant)
        assertEquals("session", initial.sessionId)
        assertEquals(1L, initial.sequence)
        assertEquals("grant", initial.grantId)
        assertEquals(60000, initial.validForMs)
        assertEquals(1234567L, initial.expiresUnixMs)
        assertEquals(5000000, initial.maxTotalVideoBps)
        assertEquals(DomainRelayState.Granted, initial.state)
        assertEquals("secret", initial.iceServers.single().credential)
        assertFalse(initial.toString().contains("secret"))
        dispatchServerMessage(ServerMessage(relay_update = grant.copy(sequence = 2, ice_servers = emptyList())), { _, _ -> }, {}, events, true)
        val renewed = events.replayCache.last() as DomainRelayUpdate
        assertEquals(2L, renewed.sequence)
        assertTrue(renewed.iceServers.isEmpty())
    }

    @Test fun plaintextCannotEnableBudgetCapabilityOrInstallGrants() = runTest {
        val events = MutableSharedFlow<SignalingEvent>(replay = 8)
        val grant = RelayUpdate(session_id = "session", sequence = 1, state = RelayState.RELAY_STATE_GRANTED)
        dispatchServerMessage(ServerMessage(session_ready = SessionReady("session", relay_grant = grant, can_request_relay = true)), { _, _ -> }, {}, events, false)
        val ready = events.replayCache.single() as SignalingEvent.SessionReady
        assertFalse(ready.canRequestRelay)
        assertNull(ready.relayGrant)
        dispatchServerMessage(ServerMessage(relay_update = grant), { _, _ -> }, {}, events, false)
        assertEquals(1, events.replayCache.size)
    }

    @Test fun relayDenialGetsDistinctEndReason() {
        assertEquals(SignalingEndReason.RelayDenied, EndReason.END_REASON_RELAY_DENIED.toDomain())
    }
}
