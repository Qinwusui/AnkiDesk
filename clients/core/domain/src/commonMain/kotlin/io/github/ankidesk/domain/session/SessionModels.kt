package io.github.ankidesk.domain.session

import io.github.ankidesk.domain.device.DevicePlatform

data class IceServerConfig(val urls: List<String>, val username: String, val credential: String)

enum class VideoQualityPreset(val wireMode: Int, val height: Int, val fps: Int) {
    Smart(1, 2160, 60),
    Smooth(3, 1080, 30),
    Detail(2, 2160, 60),
    ;

    companion object {
        fun fromKey(key: String?): VideoQualityPreset =
            when (key?.lowercase()) {
                "smooth" -> Smooth
                "detail" -> Detail
                else -> Smart
            }
    }
}

data class PeerCapabilities(
    val screenCapture: Boolean = false,
    val pointerInput: Boolean = false,
    val keyboardInput: Boolean = false,
    val touchInput: Boolean = false,
    val textInput: Boolean = false,
    val systemActions: Boolean = false,
    val displayWidth: Int = 0,
    val displayHeight: Int = 0,
    val videoCodecs: List<String> = emptyList(),
    val secureAttention: Boolean = false,
)

const val MIN_HOST_PASSWORD_LENGTH = 6

enum class ConnectionPasswordKind { Permanent, Temporary }

enum class ConnectionPasswordResult { Accepted, Rejected }

enum class RemoteSessionPhase {
    Idle,
    Signaling,
    Connecting,
    Authenticating,
    Active,
    Reconnecting,
    Failed,
}

data class RemoteSessionState(
    val sessionId: String? = null,
    val peerDeviceId: String? = null,
    val peerDeviceName: String = "",
    val phase: RemoteSessionPhase = RemoteSessionPhase.Idle,
    val forceRelay: Boolean = false,
    val usingRelay: Boolean = false,
    val relayStatus: RelayStatus = RelayStatus.Direct,
    val negotiatedCodec: String = "",
    val roundTripTimeMillis: Int? = null,
    val capabilities: PeerCapabilities = PeerCapabilities(),
    val videoWidth: Int = 0,
    val videoHeight: Int = 0,
    val errorMessage: String? = null,
    val retryAfterSeconds: Int = 0,
    val reconnectSecondsRemaining: Int = 0,
    val reconnectAttempt: Int = 0,
    val retryAvailable: Boolean = false,
    val passwordRejected: Boolean = false,
    val passwordRequired: Boolean = false,
    val pointerInputBlocked: Boolean = false,
    val displayCount: Int = 1,
    val selectedDisplay: Int = 0,
    val switchingDisplay: Boolean = false,
    val targetConnectCode: String = "",
    val peerPlatform: DevicePlatform? = null,
    val savedPasswordCleared: Boolean = false,
    val qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
    val hostBusy: Boolean = false,
    val codeDisabled: Boolean = false,
)

/** Displayed on the host only; its value is omitted from status logging. */
class LocalTemporaryPassword(val value: String)

data class HostAgentStatus(
    val hostingEnabled: Boolean = false,
    val hasAccessPassword: Boolean = false,
    val screenCaptureReady: Boolean = false,
    val inputReady: Boolean = false,
    val activeSessionId: String? = null,
    val capabilities: PeerCapabilities = PeerCapabilities(),
    val statusDetail: String = "",
    val usingRelay: Boolean = false,
    val relayStatus: RelayStatus = RelayStatus.Direct,
    val temporaryPassword: LocalTemporaryPassword? = null,
    val requireAccessPassword: Boolean = false,
    val accessPolicyConfigured: Boolean = false,
)

enum class RemoteMouseButton {
    Left,
    Right,
    Middle,
}

enum class RemoteTouchKind {
    Tap,
    LongPress,
    Swipe,
}

enum class RemoteSystemAction {
    Back,
    Home,
    Recents,
    CtrlAltDel,
}

sealed interface RemoteInputCommand {
    data class MovePointer(val normX: Float, val normY: Float) : RemoteInputCommand

    data class MouseButton(val button: RemoteMouseButton, val down: Boolean, val normX: Float, val normY: Float) : RemoteInputCommand

    data class MouseWheel(val deltaX: Float, val deltaY: Float, val normX: Float, val normY: Float) : RemoteInputCommand

    data class Key(val usbHidUsage: Int, val down: Boolean) : RemoteInputCommand

    data class TouchGesture(
        val kind: RemoteTouchKind,
        val startNormX: Float,
        val startNormY: Float,
        val endNormX: Float,
        val endNormY: Float,
        val durationMs: Int,
    ) : RemoteInputCommand

    data class Text(val text: String) : RemoteInputCommand

    data class SystemAction(val action: RemoteSystemAction) : RemoteInputCommand
}
