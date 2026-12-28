package io.github.ankidesk.signaling

import io.ktor.websocket.Frame
import io.ktor.websocket.WebSocketSession
import io.ktor.websocket.readBytes
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import io.github.ankidesk.domain.session.AccountSessionCredential
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.RelayState
import io.github.ankidesk.domain.session.RelayUpdate
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.proto.signal.v1.ClientMessage
import io.github.ankidesk.proto.signal.v1.EndReason
import io.github.ankidesk.proto.signal.v1.KickReason
import io.github.ankidesk.proto.signal.v1.RejectReason
import io.github.ankidesk.proto.signal.v1.SdpType
import io.github.ankidesk.proto.signal.v1.ServerMessage

private const val ACCOUNT_SESSION_SECRET_BYTES = 32

internal suspend fun writeBinaryMessage(ws: WebSocketSession, sendMutex: Mutex, msg: ClientMessage) {
    sendMutex.withLock {
        ws.send(Frame.Binary(true, ClientMessage.ADAPTER.encode(msg)))
    }
}

internal suspend fun readNextBinaryServerMessage(ws: WebSocketSession): ServerMessage? {
    for (frame in ws.incoming) {
        if (frame is Frame.Binary) return ServerMessage.ADAPTER.decode(frame.readBytes())
    }
    return null
}

internal suspend fun dispatchServerMessage(
    msg: ServerMessage,
    onPresenceChanged: suspend (String, Boolean) -> Unit,
    onDeviceListRefresh: suspend () -> Unit,
    eventsFlow: MutableSharedFlow<SignalingEvent>,
    secure: Boolean = false,
): Boolean {
    when {
        msg.kicked != null -> {
            eventsFlow.emit(SignalingEvent.Kicked(msg.kicked!!.reason.toDomain()))
        }

        msg.presence_update != null -> {
            onPresenceChanged(msg.presence_update!!.device_id, msg.presence_update!!.online)
        }

        msg.device_list_changed != null -> {
            onDeviceListRefresh()
        }

        msg.transfer_invite != null -> {
            val offer = requireNotNull(msg.transfer_invite)
            if (secure && offer.route in 1..3) {
                eventsFlow.emit(SignalingEvent.IncomingConnect(offer.session_id, offer.sender_device_id, offer.route))
            }
        }

        msg.incoming_connect != null -> {
            eventsFlow.emit(SignalingEvent.IncomingConnect(msg.incoming_connect!!.session_id, msg.incoming_connect!!.controller_device_id))
        }

        msg.session_ready != null -> {
            val ready = msg.session_ready!!
            eventsFlow.emit(
                SignalingEvent.SessionReady(
                    ready.session_id,
                    ready.ice_servers.map { IceServerConfig(it.urls, it.username, it.credential) },
                    ready.account_session_secret
                        .takeIf { secure && it.size == ACCOUNT_SESSION_SECRET_BYTES }
                        ?.let { AccountSessionCredential(it.toByteArray()) },
                    transferRoute = ready.transfer_route,
                    peerDeviceId = ready.peer_device_id,
                    peerDeviceName = ready.peer_device_name,
                    peerPlatform = ready.peer_platform,
                    canRequestRelay = secure && ready.can_request_relay,
                    relayGrant = ready.relay_grant?.takeIf { secure }?.toDomain(),
                ),
            )
        }

        msg.relay_update != null && secure -> {
            eventsFlow.emit(msg.relay_update!!.toDomain())
        }

        msg.sdp != null -> {
            val s = msg.sdp!!
            val mapped = if (s.type == SdpType.SDP_TYPE_OFFER) SignalingSdpType.Offer else SignalingSdpType.Answer
            eventsFlow.emit(SignalingEvent.RemoteSdp(s.session_id, mapped, s.sdp))
        }

        msg.ice != null -> {
            val c = msg.ice!!
            eventsFlow.emit(SignalingEvent.RemoteIce(c.session_id, c.candidate, c.sdp_mid, c.sdp_m_line_index))
        }

        msg.session_ended != null -> {
            eventsFlow.emit(SignalingEvent.SessionEnded(msg.session_ended!!.session_id, msg.session_ended!!.reason.toDomain()))
        }
    }
    return msg.kicked == null
}

internal fun toWebSocketUrl(serverUrl: String): String {
    val clean = serverUrl.trim().trimEnd('/')
    val wsBase =
        when {
            clean.startsWith("https://") -> "wss://${clean.removePrefix("https://")}"
            clean.startsWith("http://") -> "ws://${clean.removePrefix("http://")}"
            else -> clean
        }
    return "$wsBase/v1/signal"
}

internal fun SignalingSdpType.toProto(): SdpType =
    when (this) {
        SignalingSdpType.Offer -> SdpType.SDP_TYPE_OFFER
        SignalingSdpType.Answer -> SdpType.SDP_TYPE_ANSWER
    }

internal fun SignalingRejectReason.toProto(): RejectReason =
    when (this) {
        SignalingRejectReason.Unspecified -> RejectReason.REJECT_REASON_UNSPECIFIED
        SignalingRejectReason.Busy -> RejectReason.REJECT_REASON_BUSY
        SignalingRejectReason.LockedOut -> RejectReason.REJECT_REASON_LOCKED_OUT
        SignalingRejectReason.Declined -> RejectReason.REJECT_REASON_DECLINED
    }

internal fun EndReason.toDomain(): SignalingEndReason =
    when (this) {
        EndReason.END_REASON_PEER_CLOSED -> SignalingEndReason.PeerClosed
        EndReason.END_REASON_REJECTED -> SignalingEndReason.Rejected
        EndReason.END_REASON_TARGET_OFFLINE -> SignalingEndReason.TargetOffline
        EndReason.END_REASON_TIMEOUT -> SignalingEndReason.Timeout
        EndReason.END_REASON_NOT_AUTHORIZED -> SignalingEndReason.NotAuthorized
        EndReason.END_REASON_HOST_BUSY -> SignalingEndReason.HostBusy
        EndReason.END_REASON_CODE_DISABLED -> SignalingEndReason.CodeDisabled
        EndReason.END_REASON_RELAY_DENIED -> SignalingEndReason.RelayDenied
        EndReason.END_REASON_UNSPECIFIED -> SignalingEndReason.Unspecified
    }

internal fun KickReason.toDomain(): SignalingKickReason =
    when (this) {
        KickReason.KICK_REASON_DEVICE_REVOKED -> SignalingKickReason.DeviceRevoked
        KickReason.KICK_REASON_REPLACED -> SignalingKickReason.Replaced
        KickReason.KICK_REASON_TOKEN_EXPIRED -> SignalingKickReason.TokenExpired
        KickReason.KICK_REASON_UNSPECIFIED -> SignalingKickReason.Unspecified
    }

internal fun io.github.ankidesk.proto.signal.v1.RelayUpdate.toDomain(): RelayUpdate =
    RelayUpdate(
        sessionId = session_id,
        sequence = sequence,
        grantId = grant_id,
        state = when (state) {
            io.github.ankidesk.proto.signal.v1.RelayState.RELAY_STATE_GRANTED -> RelayState.Granted
            io.github.ankidesk.proto.signal.v1.RelayState.RELAY_STATE_DENIED -> RelayState.Denied
            io.github.ankidesk.proto.signal.v1.RelayState.RELAY_STATE_STOP -> RelayState.Stop
            else -> RelayState.Unspecified
        },
        expiresUnixMs = expires_unix_ms,
        validForMs = valid_for_ms,
        iceServers = ice_servers.map { IceServerConfig(it.urls, it.username, it.credential) },
        maxTotalVideoBps = max_total_video_bps,
    )
