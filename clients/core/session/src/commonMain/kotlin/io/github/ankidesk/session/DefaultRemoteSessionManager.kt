package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeout
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.CpaceExchange
import io.github.ankidesk.crypto.CpaceRole
import io.github.ankidesk.crypto.InvalidPeerShareException
import io.github.ankidesk.crypto.secureRandomBytes
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.SignalingEndReason
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.proto.session.v1.AccessCredentialKind
import io.github.ankidesk.proto.session.v1.AuthRejectCode
import io.github.ankidesk.proto.session.v1.AuthResult
import io.github.ankidesk.proto.session.v1.ChannelPulse
import io.github.ankidesk.proto.session.v1.ControlMessage
import io.github.ankidesk.proto.session.v1.CpaceClientFinish
import io.github.ankidesk.proto.session.v1.CpaceClientHello
import io.github.ankidesk.proto.session.v1.CpaceServerHello
import io.github.ankidesk.proto.session.v1.Disconnect
import io.github.ankidesk.proto.session.v1.InBandSdp
import io.github.ankidesk.proto.session.v1.InBandSdpType
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerEvent
import io.github.ankidesk.webrtc.RemoteVideoSink
import io.github.ankidesk.webrtc.WebRtcEngine

private const val CONNECT_TIMEOUT_MS = 25_000L
private const val UUID_BYTES = 16
private const val UUID_VERSION_INDEX = 6
private const val UUID_VARIANT_INDEX = 8
private const val LOW_NIBBLE_MASK = 0x0f
private const val VERSION_4_BITS = 0x40
private const val VARIANT_MASK = 0x3f
private const val VARIANT_RFC4122 = 0x80
private const val HEX_MASK = 0xff
private const val HEX_RADIX = 16
private const val UUID_STRING_LENGTH = 36
private val UUID_DASH_POSITIONS = setOf(4, 6, 8, 10)

@Suppress("TooManyFunctions") // Implements both controller and host public APIs.
class DefaultRemoteSessionManager(
    signaling: SignalingService,
    webrtc: WebRtcEngine,
    hostAdapter: HostPlatformAdapter,
    localDeviceIdProvider: () -> String?,
    scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.Default),
    clipboardEnabled: Boolean = false,
    clipboardAutoSync: () -> Boolean = { false },
    proxyActive: () -> Boolean = { false },
) : RemoteControlController,
    HostAgentController {
    private val controller =
        RemoteSessionController(signaling, webrtc, localDeviceIdProvider, scope, clipboardEnabled, clipboardAutoSync, proxyActive)
    private val hostCoordinator =
        HostSessionCoordinator(signaling, webrtc, hostAdapter, localDeviceIdProvider, scope, clipboardEnabled, clipboardAutoSync, proxyActive) {
            controller.sessionState.value.phase
                .let { it != RemoteSessionPhase.Idle && it != RemoteSessionPhase.Failed }
        }

    suspend fun disconnectActiveHostSession() = hostCoordinator.disconnectActiveSession()

    suspend fun stopHostingAndClearPassword() = hostCoordinator.stopAndClear()

    override val sessionState: StateFlow<RemoteSessionState> = controller.sessionState
    val remoteVideoSink: StateFlow<RemoteVideoSink?> = controller.remoteVideoSink
    override val hostStatus: StateFlow<HostAgentStatus> = hostCoordinator.hostStatus
    val controllerExchange: StateFlow<SessionExchange?> = controller.exchange.asStateFlow()
    val hostExchange: StateFlow<SessionExchange?> = hostCoordinator.exchange.asStateFlow()

    override fun setAccessPassword(password: String) = hostCoordinator.setAccessPassword(password)

    override fun setRequireAccessPassword(required: Boolean) = hostCoordinator.setRequireAccessPassword(required)

    override fun refreshTemporaryPassword() = hostCoordinator.refreshTemporaryPassword()

    suspend fun restoreHostAccessPolicy(permanent: String, required: Boolean) = hostCoordinator.restoreAccessPolicy(permanent, required)

    override fun setHostingEnabled(enabled: Boolean) = hostCoordinator.setHostingEnabled(enabled)

    override fun refreshHostReadiness() = hostCoordinator.refreshHostReadiness()

    override suspend fun disconnectActiveGuest() = hostCoordinator.disconnectActiveGuest()

    override suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) {
        connectWithPasswordResult(targetDeviceId, targetDeviceName, accessPassword, forceRelay, onPasswordResult = null)
    }

    suspend fun connectWithPasswordResult(
        deviceId: String,
        deviceName: String,
        password: String,
        forceRelay: Boolean,
        passwordKind: ConnectionPasswordKind = ConnectionPasswordKind.Permanent,
        onPasswordResult: ((ConnectionPasswordResult, String) -> Unit)?,
    ): Boolean = connectDisplays(deviceId, deviceName, password, forceRelay, passwordKind, onPasswordResult, 1)

    suspend fun connectDisplays(
        deviceId: String,
        deviceName: String,
        password: String,
        forceRelay: Boolean,
        passwordKind: ConnectionPasswordKind,
        onPasswordResult: ((ConnectionPasswordResult, String) -> Unit)?,
        displays: Int,
        qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
        usedSavedPassword: Boolean = false,
    ): Boolean =
        hostCoordinator.runAsController {
            require(displays in 1..3)
            controller.start(
                ControllerRequest(
                    deviceId,
                    deviceName,
                    password,
                    forceRelay,
                    onPasswordResult,
                    passwordKind,
                    displays,
                    qualityPreset = qualityPreset,
                    autoDisplays = displays == 1,
                    usedSavedPassword = usedSavedPassword,
                ),
            )
        }

    suspend fun connectByCode(
        connectCode: String,
        password: String,
        forceRelay: Boolean = false,
        passwordKind: ConnectionPasswordKind = ConnectionPasswordKind.Permanent,
        onPasswordResult: ((ConnectionPasswordResult, String) -> Unit)? = null,
        qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
        usedSavedPassword: Boolean = false,
    ): Boolean =
        hostCoordinator.runAsController {
            controller.start(
                ControllerRequest(
                    deviceId = "",
                    deviceName = connectCode,
                    password = password,
                    forceRelay = forceRelay,
                    onPasswordResult = onPasswordResult,
                    passwordKind = passwordKind,
                    displays = 1,
                    connectCode = connectCode,
                    qualityPreset = qualityPreset,
                    autoDisplays = true,
                    usedSavedPassword = usedSavedPassword,
                ),
            )
        }

    override suspend fun retry() {
        hostCoordinator.runAsController { controller.retry() }
    }

    suspend fun selectDisplay(sessionId: String, index: Int) = controller.selectDisplay(sessionId, index)

    override fun sendInput(command: RemoteInputCommand) = controller.sendInput(command)

    override suspend fun disconnect(reason: String) = controller.disconnect(reason)
}

internal class PakeCredential(val secret: ByteArray, val kind: AccessCredentialKind, val resumeId: String = "")

internal suspend fun performControllerCpace(
    sessionId: String,
    controllerId: String,
    hostId: String,
    credential: PakeCredential,
    pc: AnkiPeerConnection,
    controlCh: AnkiDataChannel,
    scope: CoroutineScope,
    onDisplayInfo: suspend (Int, Int) -> Unit,
    onCodecNegotiated: suspend (String) -> Unit,
    onPointerStatus: suspend (Boolean) -> Unit,
    onFail: suspend (String) -> Unit,
    displays: DisplaySelection? = null,
    onDisplayAck: suspend (DisplaySelection.Route) -> Unit = {},
    clientOptions: ByteArray? = null,
    autoDisplays: Boolean = false,
    onAutoDisplays: suspend (DisplaySelection) -> Unit = {},
    onSingleDisplayPulse: (ChannelPulse) -> Unit = {},
): AuthResult? {
    val localFp = pc.localFingerprint ?: error("Missing local DTLS fingerprint")
    val remoteFp = pc.remoteFingerprint ?: error("Missing remote DTLS fingerprint")
    val ci = CpaceSessionAuth.buildChannelIdentifier(sessionId, controllerId, hostId, localFp, remoteFp)
    val exchange =
        try {
            CpaceExchange.start(credential.secret, ci, sessionId.encodeToByteArray())
        } finally {
            credential.secret.fill(0)
        }
    val options = clientOptions ?: displays?.options ?: byteArrayOf()
    val authDeferred = CompletableDeferred<AuthResult?>()
    val authorization = ControllerAuthorization()
    var activeDisplays = displays
    val listener =
        scope.launch(start = CoroutineStart.UNDISPATCHED) {
            controlCh.incoming.collect { bytes ->
                handleControllerControlMessage(
                    msg = ControlMessage.ADAPTER.decode(bytes),
                    exchange = exchange,
                    ci = ci,
                    pc = pc,
                    controlCh = controlCh,
                    authDeferred = authDeferred,
                    authorization = authorization,
                    displays = activeDisplays,
                    onDisplayAck = onDisplayAck,
                    autoDisplays = autoDisplays,
                    clientOptions = options,
                    onAutoDisplays = { discovered ->
                        activeDisplays = discovered
                        onAutoDisplays(discovered)
                    },
                    onSingleDisplayPulse = onSingleDisplayPulse,
                    localFp = localFp,
                    remoteFp = remoteFp,
                    onDisplayInfo = onDisplayInfo,
                    onCodecNegotiated = onCodecNegotiated,
                    onPointerStatus = onPointerStatus,
                    onFail = onFail,
                )
            }
        }
    val hello = CpaceClientHello(
        exchange.share.toByteString(), associated_data = options.toByteString(), credential_kind = credential.kind,
        resume_session_id = credential.resumeId, supports_channel_pulse = displays != null || autoDisplays,
    )
    check(controlCh.send(ControlMessage.ADAPTER.encode(ControlMessage(cpace_client_hello = hello))))
    return try {
        withTimeout(if (displays == null && !autoDisplays) CONNECT_TIMEOUT_MS else 52_000L) { authDeferred.await() }
    } catch (e: CancellationException) {
        listener.cancel()
        throw e
    }
}

private class ControllerAuthorization {
    var proofReceived = false
    var proved = false
    var granted = false
}

private suspend fun handleControllerControlMessage(
    msg: ControlMessage,
    exchange: CpaceExchange,
    ci: ByteArray,
    pc: AnkiPeerConnection,
    controlCh: AnkiDataChannel,
    authDeferred: CompletableDeferred<AuthResult?>,
    authorization: ControllerAuthorization,
    displays: DisplaySelection?,
    onDisplayAck: suspend (DisplaySelection.Route) -> Unit,
    autoDisplays: Boolean,
    clientOptions: ByteArray,
    onAutoDisplays: suspend (DisplaySelection) -> Unit,
    onSingleDisplayPulse: (ChannelPulse) -> Unit,
    localFp: String,
    remoteFp: String,
    onDisplayInfo: suspend (Int, Int) -> Unit,
    onCodecNegotiated: suspend (String) -> Unit,
    onPointerStatus: suspend (Boolean) -> Unit,
    onFail: suspend (String) -> Unit,
) {
    when {
        msg.cpace_server_hello != null -> {
            check(!authDeferred.isCompleted && !authorization.proofReceived)
            authorization.proofReceived = true
            val serverHello = msg.cpace_server_hello!!
            authorization.proved = processServerHello(serverHello, exchange, ci, controlCh, clientOptions)
            if (authorization.proved && displays == null && autoDisplays) {
                val count = runCatching { parseAutoDisplayAnswer(serverHello.associated_data.toByteArray()) }.getOrNull()
                if (count != null) onAutoDisplays(DisplaySelection(count, clientOptions))
            }
        }

        msg.auth_result != null -> {
            check(!authDeferred.isCompleted)
            val res = msg.auth_result!!
            if (res.accepted && !authorization.proved) {
                onFail("Security check failed: mutual key confirmation failed (MITM)")
                authDeferred.complete(null)
            } else {
                if (res.accepted) {
                    validateDisplays(res.capabilities, displays?.count ?: 1)
                    authorization.granted = true
                }
                authDeferred.complete(res)
            }
        }

        msg.in_band_sdp != null -> {
            check(authorization.granted)
            applyInBandOffer(msg.in_band_sdp!!, pc, controlCh, onCodecNegotiated, displays, localFp, remoteFp)
        }

        msg.pulse != null -> {
            check(authorization.granted)
            val pulse = msg.pulse!!
            if (displays != null) {
                displays.receivePulse(pulse, controlCh)
            } else {
                check(autoDisplays)
                replySingleDisplayPulse(pulse, controlCh, onSingleDisplayPulse)
            }
        }

        msg.display_subscription != null -> {
            check(authorization.granted)
            onDisplayAck(checkNotNull(displays).acknowledge(msg.display_subscription!!))
        }

        msg.in_band_ice != null -> {
            check(authorization.granted)
            runCatchingNonCancel {
                pc.addIceCandidate(
                    msg.in_band_ice!!.candidate,
                    msg.in_band_ice!!.sdp_mid,
                    msg.in_band_ice!!.sdp_m_line_index,
                )
            }
        }

        msg.display_info != null && displays == null && authorization.granted -> {
            onDisplayInfo(msg.display_info!!.width, msg.display_info!!.height)
        }

        msg.pointer_input_status != null && authorization.proved -> {
            onPointerStatus(msg.pointer_input_status!!.blocked)
        }

        msg.disconnect != null -> {
            onFail(msg.disconnect!!.reason)
            authDeferred.complete(null)
        }
    }
}

internal fun replySingleDisplayPulse(
    pulse: ChannelPulse,
    controlCh: AnkiDataChannel,
    onSingleDisplayPulse: (ChannelPulse) -> Unit,
) {
    require(pulse.nonce.size == 16 && !pulse.reply && pulse.input_epoch.size in setOf(0, 16))
    onSingleDisplayPulse(pulse)
    val reply = ChannelPulse(nonce = pulse.nonce, reply = true)
    check(controlCh.send(ControlMessage.ADAPTER.encode(ControlMessage(pulse = reply))))
}

internal fun processServerHello(
    serverHello: CpaceServerHello,
    exchange: CpaceExchange,
    ci: ByteArray,
    controlCh: AnkiDataChannel,
    options: ByteArray,
): Boolean {
    val key =
        try {
            exchange.finish(CpaceRole.Initiator, options, serverHello.share.toByteArray(), serverHello.associated_data.toByteArray())
        } catch (_: InvalidPeerShareException) {
            // An invalid share must never enter the confirmation path with
            // a predictable fallback key. Do not send a finish message.
            return false
        }
    val expectedMac = CpaceSessionAuth.deriveResponderMac(key, ci)
    val initiatorMac = CpaceSessionAuth.deriveInitiatorMac(key, ci)
    key.fill(0)
    return try {
        val verified = CpaceSessionAuth.constantTimeEquals(expectedMac, serverHello.responder_mac.toByteArray())
        val finish = ControlMessage(cpace_client_finish = CpaceClientFinish(initiator_mac = initiatorMac.toByteString()))
        check(controlCh.send(ControlMessage.ADAPTER.encode(finish)))
        verified
    } finally {
        expectedMac.fill(0)
        initiatorMac.fill(0)
    }
}

internal suspend fun awaitSessionReady(signaling: SignalingService, sessionId: String): SignalingEvent.SessionReady =
    withTimeout(CONNECT_TIMEOUT_MS) {
        val ev =
            signaling.events.first {
                (it is SignalingEvent.SessionReady && it.sessionId == sessionId) ||
                    (it is SignalingEvent.SessionEnded && it.sessionId == sessionId)
            }
        when (ev) {
            is SignalingEvent.SessionReady -> ev.also { require(it.transferRoute == 0) }
            is SignalingEvent.SessionEnded -> throw SessionEndedException(ev.reason)
            else -> error("Unexpected signaling event")
        }
    }

private suspend fun applyInBandOffer(
    inBand: InBandSdp,
    pc: AnkiPeerConnection,
    controlCh: AnkiDataChannel,
    onCodecNegotiated: suspend (String) -> Unit,
    displays: DisplaySelection?,
    localFp: String,
    remoteFp: String,
) {
    if (inBand.type != InBandSdpType.IN_BAND_SDP_TYPE_OFFER) return
    val mids = displays?.let { displayMids(inBand.sdp, remoteFp, it.count, offer = true) }
    if (mids != null) displays.bind(mids.drop(1))
    pc.setRemoteDescription(SignalingSdpType.Offer, inBand.sdp)
    val answer = pc.createAnswer()
    if (displays != null) check(displayMids(answer, localFp, displays.count, offer = false) == mids)
    pc.setLocalDescription(SignalingSdpType.Answer, answer)
    onCodecNegotiated(extractVideoCodecFromSdp(answer))
    val reply = ControlMessage(in_band_sdp = InBandSdp(type = InBandSdpType.IN_BAND_SDP_TYPE_ANSWER, sdp = answer))
    check(controlCh.send(ControlMessage.ADAPTER.encode(reply)))
    displays?.answered()
}

private fun extractVideoCodecFromSdp(sdp: String): String {
    val lines = sdp.lineSequence().map { it.trim() }.toList()
    val primaryPt =
        lines
            .firstOrNull { it.startsWith("m=video ") }
            ?.split(' ')
            ?.getOrNull(3)
    val rtpmapPrefix = primaryPt?.let { "a=rtpmap:$it " }
    return if (rtpmapPrefix == null) {
        ""
    } else {
        lines
            .firstOrNull { it.startsWith(rtpmapPrefix) }
            ?.removePrefix(rtpmapPrefix)
            ?.substringBefore('/')
            ?.uppercase()
            .orEmpty()
    }
}

@Suppress("TooGenericExceptionCaught")
internal suspend inline fun runCatchingNonCancel(block: () -> Unit) {
    try {
        block()
    } catch (e: CancellationException) {
        throw e
    } catch (_: Exception) {
    }
}

internal fun randomUuidV4(): String {
    val bytes = secureRandomBytes(UUID_BYTES)
    bytes[UUID_VERSION_INDEX] = ((bytes[UUID_VERSION_INDEX].toInt() and LOW_NIBBLE_MASK) or VERSION_4_BITS).toByte()
    bytes[UUID_VARIANT_INDEX] = ((bytes[UUID_VARIANT_INDEX].toInt() and VARIANT_MASK) or VARIANT_RFC4122).toByte()
    val sb = StringBuilder(UUID_STRING_LENGTH)
    for (i in bytes.indices) {
        if (i in UUID_DASH_POSITIONS) sb.append('-')
        sb.append((bytes[i].toInt() and HEX_MASK).toString(HEX_RADIX).padStart(2, '0'))
    }
    return sb.toString()
}

internal fun authErrorText(code: AuthRejectCode, retryAfterSec: Int): String =
    when (code) {
        AuthRejectCode.AUTH_REJECT_CODE_LOCKED_OUT -> "Too many failed attempts; retry in ${retryAfterSec}s"
        AuthRejectCode.AUTH_REJECT_CODE_MITM_MISMATCH -> "Security check failed: DTLS fingerprint mismatch"
        AuthRejectCode.AUTH_REJECT_CODE_NOT_HOSTING -> "Host device is not accepting connections"
        AuthRejectCode.AUTH_REJECT_CODE_PASSWORD_REQUIRED -> "Enter the remote device's access password"
        else -> "Invalid access password or MITM fingerprint mismatch"
    }

internal fun endReasonMessage(reason: SignalingEndReason): String =
    when (reason) {
        SignalingEndReason.TargetOffline -> "Target device is offline"
        SignalingEndReason.Rejected -> "Connection rejected by host"
        SignalingEndReason.Timeout -> "Connection timed out"
        SignalingEndReason.NotAuthorized -> "Session not authorized"
        SignalingEndReason.HostBusy -> "Host is busy in another session"
        SignalingEndReason.RelayDenied -> "Relay access denied by server policy or budget"
        SignalingEndReason.CodeDisabled -> "Connect code access is disabled on the host"
        SignalingEndReason.PeerClosed -> "Remote peer disconnected"
        SignalingEndReason.Unspecified -> "Session ended"
    }
