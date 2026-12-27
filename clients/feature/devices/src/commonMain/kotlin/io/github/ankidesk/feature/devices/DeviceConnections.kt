package io.github.ankidesk.feature.devices

import io.github.ankidesk.domain.session.ConnectionPasswordKind

/** The app owns credential storage and handles a definitive result from session authentication. */
interface DeviceConnections {
    val canRememberPassword: Boolean

    suspend fun hasPassword(deviceId: String): Boolean

    suspend fun forgetPassword(deviceId: String)

    suspend fun connect(
        target: DeviceConnectionTarget,
        password: String,
        remember: Boolean,
        forceRelay: Boolean,
        kind: ConnectionPasswordKind = ConnectionPasswordKind.Permanent,
    ): Boolean

    suspend fun connectByCode(
        connectCode: String,
        password: String = "",
        remember: Boolean = false,
        knownPeerDeviceId: String = "",
    ): Boolean = false
}

data class DeviceConnectionTarget(val id: String, val name: String, val displays: Int = 1)
