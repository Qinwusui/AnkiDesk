package io.github.ankidesk.domain.device

import kotlinx.coroutines.flow.Flow

interface DeviceRepository {
    /** The account's devices as last known locally. Emits again whenever that knowledge changes. */
    fun observeDevices(): Flow<List<Device>>

    /** Fetches the device list from the server and updates what [observeDevices] emits. */
    suspend fun refreshDevices()

    /** Registers or updates the current client device for the signed-in account. */
    suspend fun ensureCurrentDeviceRegistered(): Device

    /** Refreshes the current device's online presence TTL on the server. */
    suspend fun sendHeartbeat()

    /** Marks the current device offline on the server. */
    suspend fun markCurrentDeviceOffline()

    /** Revokes [deviceId] on the server and removes it from the local list. */
    suspend fun revokeDevice(deviceId: String)

    /** Rotates the current device's 9-digit connect code on the server. */
    suspend fun rotateConnectCode(): Device = throw UnsupportedOperationException("Connect code rotation unavailable")

    /** Enables or disables cross-account connections via this device's 9-digit connect code. */
    suspend fun setAllowCodeConnect(allow: Boolean): Device = throw UnsupportedOperationException("Connect code settings unavailable")
}
