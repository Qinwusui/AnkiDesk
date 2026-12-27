package io.github.ankidesk.domain.device

class EnsureCurrentDeviceUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke(): Device = repository.ensureCurrentDeviceRegistered()
}

class RefreshDevicesUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke() {
        repository.refreshDevices()
    }
}

class HeartbeatDeviceUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke() {
        repository.sendHeartbeat()
    }
}

class RevokeDeviceUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke(deviceId: String) {
        repository.revokeDevice(deviceId)
    }
}

class RotateConnectCodeUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke(): Device = repository.rotateConnectCode()
}

class SetAllowCodeConnectUseCase(private val repository: DeviceRepository) {
    suspend operator fun invoke(allow: Boolean): Device = repository.setAllowCodeConnect(allow)
}
