package io.github.ankidesk.domain.session

import kotlinx.coroutines.flow.StateFlow

class ObserveRemoteSessionUseCase(private val controller: RemoteControlController) {
    operator fun invoke(): StateFlow<RemoteSessionState> = controller.sessionState
}

class ConnectToDeviceUseCase(private val controller: RemoteControlController) {
    suspend operator fun invoke(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) =
        controller.connect(targetDeviceId, targetDeviceName, accessPassword, forceRelay)
}

class RetryRemoteSessionUseCase(private val controller: RemoteControlController) {
    suspend operator fun invoke() = controller.retry()
}

class SendRemoteInputUseCase(private val controller: RemoteControlController) {
    operator fun invoke(command: RemoteInputCommand) = controller.sendInput(command)
}

class DisconnectRemoteSessionUseCase(private val controller: RemoteControlController) {
    suspend operator fun invoke(reason: String = "user_disconnect") = controller.disconnect(reason)
}

class ObserveHostStatusUseCase(private val host: HostAgentController) {
    operator fun invoke(): StateFlow<HostAgentStatus> = host.hostStatus
}

class ConfigureHostAgentUseCase(private val host: HostAgentController) {
    fun setPassword(password: String) = host.setAccessPassword(password)

    fun setRequireAccessPassword(required: Boolean) = host.setRequireAccessPassword(required)

    fun refreshTemporaryPassword() = host.refreshTemporaryPassword()

    fun setEnabled(enabled: Boolean) = host.setHostingEnabled(enabled)

    fun refreshReadiness() = host.refreshHostReadiness()

    suspend fun disconnectGuest() = host.disconnectActiveGuest()
}
