package io.github.ankidesk.domain.session

import kotlinx.coroutines.flow.StateFlow

interface RemoteControlController {
    val sessionState: StateFlow<RemoteSessionState>

    suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean)

    suspend fun retry() = Unit

    fun sendInput(command: RemoteInputCommand)

    suspend fun disconnect(reason: String = "user_disconnect")
}

interface HostAgentController {
    val hostStatus: StateFlow<HostAgentStatus>

    fun setAccessPassword(password: String)

    fun setRequireAccessPassword(required: Boolean) = Unit

    fun refreshTemporaryPassword() = Unit

    fun setHostingEnabled(enabled: Boolean)

    fun refreshHostReadiness()

    suspend fun disconnectActiveGuest()
}
