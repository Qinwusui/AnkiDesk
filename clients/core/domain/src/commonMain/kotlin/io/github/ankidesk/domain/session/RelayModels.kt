package io.github.ankidesk.domain.session

/** Includes device sleep, unlike platform uptime clocks. Never persisted across process starts. */
expect fun relayElapsedRealtimeMillis(): Long

enum class RelayAction { Renew, Release }
enum class RelayState { Granted, Denied, Stop, Unspecified }
enum class RelayStatus { Direct, Requested, Active, Stopped, Denied }

/** Contains temporary ICE credentials. Deliberately has no generated toString/copy diagnostics. */
class RelayUpdate(
    val sessionId: String,
    val sequence: Long,
    val grantId: String,
    val state: RelayState,
    val expiresUnixMs: Long,
    val validForMs: Int,
    val iceServers: List<IceServerConfig> = emptyList(),
    val maxTotalVideoBps: Int = 0,
    val receivedElapsedMs: Long = relayElapsedRealtimeMillis(),
) : SignalingEvent
