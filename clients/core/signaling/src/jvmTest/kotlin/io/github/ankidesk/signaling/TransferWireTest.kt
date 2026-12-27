package io.github.ankidesk.signaling

import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.proto.signal.v1.EndReason
import io.github.ankidesk.proto.signal.v1.ServerMessage
import io.github.ankidesk.proto.signal.v1.SessionEnded
import io.github.ankidesk.proto.signal.v1.SessionReady
import io.github.ankidesk.proto.signal.v1.TransferInvite
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class TransferWireTest {
    @Test fun fileInviteCannotBeDowngradedToDesktopOrDeliveredOnPlainWebsocket() =
        runTest {
            val events = MutableSharedFlow<SignalingEvent>(replay = 8)

            suspend fun invite(route: Int, secure: Boolean) {
                val invitation = TransferInvite(session_id = "session", sender_device_id = "sender", route = route)
                val msg = ServerMessage(transfer_invite = invitation)
                val parsed = ServerMessage.ADAPTER.decode(ServerMessage.ADAPTER.encode(msg))
                dispatchServerMessage(parsed, { _, _ -> }, {}, events, secure)
            }
            invite(1, false)
            invite(0, true)
            invite(4, true)
            assertTrue(events.replayCache.isEmpty())
            for (route in 1..3) invite(route, true)
            assertEquals<List<SignalingEvent>>((1..3).map { SignalingEvent.IncomingConnect("session", "sender", it) }, events.replayCache)
        }

    @Test fun sessionReadyPeerFieldsAndHostBusyOrCodeDisabledEndReasonsMapProperly() =
        runTest {
            val events = MutableSharedFlow<SignalingEvent>(replay = 8)
            val ready =
                ServerMessage(
                    session_ready =
                        SessionReady(
                            session_id = "s-code",
                            peer_device_id = "dev-host",
                            peer_device_name = "Studio Mac",
                            peer_platform = "macos",
                        ),
                )
            val busy = ServerMessage(session_ended = SessionEnded("s-busy", EndReason.END_REASON_HOST_BUSY))
            val disabled = ServerMessage(session_ended = SessionEnded("s-off", EndReason.END_REASON_CODE_DISABLED))
            for (msg in listOf(ready, busy, disabled)) {
                val parsed = ServerMessage.ADAPTER.decode(ServerMessage.ADAPTER.encode(msg))
                dispatchServerMessage(parsed, { _, _ -> }, {}, events, true)
            }
            val emittedReady = events.replayCache[0] as SignalingEvent.SessionReady
            assertEquals("dev-host", emittedReady.peerDeviceId)
            assertEquals("Studio Mac", emittedReady.peerDeviceName)
            assertEquals("macos", emittedReady.peerPlatform)
            assertEquals(SignalingEvent.SessionEnded("s-busy", SignalingEndReason.HostBusy), events.replayCache[1])
            assertEquals(SignalingEvent.SessionEnded("s-off", SignalingEndReason.CodeDisabled), events.replayCache[2])
        }
}
