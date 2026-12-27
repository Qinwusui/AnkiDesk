package io.github.ankidesk.feature.devices

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.LogoutUseCase
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.EnsureCurrentDeviceUseCase
import io.github.ankidesk.domain.device.HeartbeatDeviceUseCase
import io.github.ankidesk.domain.device.ObserveDevicesUseCase
import io.github.ankidesk.domain.device.RefreshDevicesUseCase
import io.github.ankidesk.domain.device.RevokeDeviceUseCase
import io.github.ankidesk.domain.device.RotateConnectCodeUseCase
import io.github.ankidesk.domain.device.SetAllowCodeConnectUseCase
import io.github.ankidesk.domain.device.normalizeConnectCode
import io.github.ankidesk.domain.session.ConfigureHostAgentUseCase
import io.github.ankidesk.domain.session.ConnectToDeviceUseCase
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.ObserveHostStatusUseCase
import io.github.ankidesk.domain.session.TrackpadSensitivity
import io.github.ankidesk.ui.mvi.Store

const val DEFAULT_HEARTBEAT_INTERVAL_MS = 15_000L

enum class HostAccessSaveState { Idle, Saving, Failed }

enum class DeviceIssue { Refresh, UpdateCode, InvalidCode, Revoke, SaveRemark }

internal fun validRemark(text: String): Boolean =
    text.length <= 40 &&
        text.none { it.isISOControl() || it in '\u2028'..'\u202E' || it in '\u2066'..'\u2069' }

enum class DevicesViewMode {
    List,
    Cards,
}

// Normalize only old auto-generated PC names, not editable local remarks or custom names.
internal fun Device.withCurrentAppName(): Device {
    if (platform != DevicePlatform.MacOs && platform != DevicePlatform.Windows) return this
    return when (name) {
        "AnkiDesk Native", "AnkiDesk Native Preview", "AnkiDesk Community Preview", "AnkiDesk Preview" -> copy(name = "AnkiDesk")
        else -> this
    }
}

data class DevicesUiState(
    val user: AccountUser,
    val currentDeviceId: String?,
    val devices: List<Device> = emptyList(),
    val selectedDeviceId: String? = null,
    val viewMode: DevicesViewMode = DevicesViewMode.List,
    val loading: Boolean = false,
    val busyDeviceId: String? = null,
    val issue: DeviceIssue? = null,
    val canHostLocally: Boolean = false,
    val hostStatus: HostAgentStatus = HostAgentStatus(),
    val forceRelay: Boolean = false,
    val canRememberPassword: Boolean = false,
    val savedPasswordDeviceId: String? = null,
    val trackpadSensitivity: Int = TrackpadSensitivity.DEFAULT_PERCENT,
    val connectCodeBusy: Boolean = false,
    val remarks: Map<String, String> = emptyMap(),
) {
    val selectedDevice: Device? get() = devices.firstOrNull { it.id == selectedDeviceId }
    val currentDevice: Device? get() = devices.firstOrNull { it.id == currentDeviceId }

    fun displayName(device: Device): String = remarks[device.id] ?: device.name
}

sealed interface DevicesIntent {
    sealed interface HostSettings : DevicesIntent

    data object Start : DevicesIntent

    data object Refresh : DevicesIntent

    data class SelectDevice(val deviceId: String?) : DevicesIntent

    data class SetDeviceRemark(val deviceId: String, val value: String) : DevicesIntent

    data class SetViewMode(val mode: DevicesViewMode) : DevicesIntent

    data class RevokeDevice(val deviceId: String) : DevicesIntent

    class SaveHostPassword(val password: String) : HostSettings

    data class SetRequireAccessPassword(val required: Boolean) : HostSettings

    data object RefreshTemporaryPassword : HostSettings

    data class SetHostingEnabled(val enabled: Boolean) : HostSettings

    data object RefreshHostReadiness : HostSettings

    data object DisconnectGuest : HostSettings

    data object RotateConnectCode : HostSettings

    data class SetAllowCodeConnect(val allow: Boolean) : HostSettings

    data class SetTrackpadSensitivity(val percent: Int) : DevicesIntent

    data class SetForceRelay(val enabled: Boolean) : DevicesIntent

    class ConnectDevice(
        val deviceId: String,
        val deviceName: String,
        val accessPassword: String,
        val remember: Boolean = false,
        val kind: ConnectionPasswordKind = ConnectionPasswordKind.Permanent,
        val displays: Int = 1,
    ) : DevicesIntent

    class ConnectByCode(
        val connectCode: String,
        val password: String = "",
        val remember: Boolean = false,
    ) : DevicesIntent

    data class SavedPassword(val deviceId: String, val forget: Boolean = false) : DevicesIntent

    data object SignOut : DevicesIntent
}

sealed interface DevicesEffect {
    data object SignedOut : DevicesEffect
}

@Suppress("LongParameterList")
class DevicesStore(
    user: AccountUser,
    initialCurrentDeviceId: String?,
    private val observeDevices: ObserveDevicesUseCase,
    private val ensureCurrentDevice: EnsureCurrentDeviceUseCase,
    private val refreshDevices: RefreshDevicesUseCase,
    private val heartbeatDevice: HeartbeatDeviceUseCase,
    private val revokeDevice: RevokeDeviceUseCase,
    private val logout: LogoutUseCase,
    private val observeHostStatus: ObserveHostStatusUseCase? = null,
    private val configureHostAgent: ConfigureHostAgentUseCase? = null,
    private val connectToDevice: ConnectToDeviceUseCase? = null,
    canHostLocally: Boolean = false,
    private val heartbeatIntervalMs: Long = DEFAULT_HEARTBEAT_INTERVAL_MS,
    private val deviceConnections: DeviceConnections? = null,
    initialTrackpadSensitivity: Int = TrackpadSensitivity.DEFAULT_PERCENT,
    private val onTrackpadSensitivityChanged: (Int) -> Unit = {},
    private val rotateConnectCode: RotateConnectCodeUseCase? = null,
    private val setAllowCodeConnect: SetAllowCodeConnectUseCase? = null,
    private val readRemark: (String) -> String? = { null },
    private val writeRemark: (String, String?) -> Unit = { _, _ -> },
    scope: CoroutineScope,
    private val storeScope: CoroutineScope = CoroutineScope(scope.coroutineContext + SupervisorJob(scope.coroutineContext[Job])),
) : Store<DevicesUiState, DevicesIntent, DevicesEffect>(
        initialState =
            DevicesUiState(
                user = user,
                currentDeviceId = initialCurrentDeviceId,
                canHostLocally = canHostLocally,
                canRememberPassword = deviceConnections?.canRememberPassword == true,
                trackpadSensitivity = TrackpadSensitivity.clamp(initialTrackpadSensitivity),
            ),
        scope = storeScope,
    ) {
    private var observerJob: Job? = null
    private var hostObserverJob: Job? = null
    private var heartbeatJob: Job? = null

    fun close() {
        storeScope.cancel()
    }

    override suspend fun handle(intent: DevicesIntent) {
        when (intent) {
            DevicesIntent.Start -> {
                startSync()
            }

            DevicesIntent.Refresh -> {
                syncNow()
            }

            is DevicesIntent.SelectDevice -> {
                reduce { it.copy(selectedDeviceId = intent.deviceId) }
            }

            is DevicesIntent.SetDeviceRemark -> {
                saveRemark(intent.deviceId, intent.value.trim())
            }

            is DevicesIntent.SetViewMode -> {
                reduce { it.copy(viewMode = intent.mode) }
            }

            is DevicesIntent.RevokeDevice -> {
                performRevoke(intent.deviceId)
            }

            is DevicesIntent.HostSettings -> {
                applyHostSettings(intent)
            }

            is DevicesIntent.SetTrackpadSensitivity -> {
                val percent = TrackpadSensitivity.clamp(intent.percent)
                onTrackpadSensitivityChanged(percent)
                reduce { it.copy(trackpadSensitivity = percent) }
            }

            is DevicesIntent.SetForceRelay -> {
                reduce { it.copy(forceRelay = intent.enabled) }
            }

            is DevicesIntent.ConnectDevice -> {
                performConnect(intent)
            }

            is DevicesIntent.ConnectByCode -> {
                performConnectByCode(intent)
            }

            is DevicesIntent.SavedPassword -> {
                updateSavedPassword(intent.deviceId, intent.forget)
            }

            DevicesIntent.SignOut -> {
                performSignOut()
            }
        }
    }

    private fun saveRemark(id: String, value: String) {
        if (!validRemark(value) || state.value.devices.none { it.id == id }) return
        try {
            writeRemark(id, value.ifEmpty { null })
            reduce { current ->
                val updated = if (value.isEmpty()) current.remarks - id else current.remarks + (id to value)
                current.copy(remarks = updated, issue = current.issue?.takeUnless { it == DeviceIssue.SaveRemark })
            }
        } catch (e: CancellationException) {
            throw e
        } catch (_: Exception) {
            reduce { it.copy(issue = DeviceIssue.SaveRemark) }
        }
    }

    private suspend fun applyHostSettings(intent: DevicesIntent.HostSettings) {
        when (intent) {
            is DevicesIntent.SaveHostPassword -> {
                configureHostAgent?.setPassword(intent.password)
            }

            is DevicesIntent.SetRequireAccessPassword -> {
                configureHostAgent?.setRequireAccessPassword(intent.required)
            }

            DevicesIntent.RefreshTemporaryPassword -> {
                configureHostAgent?.refreshTemporaryPassword()
            }

            is DevicesIntent.SetHostingEnabled -> {
                configureHostAgent?.setEnabled(intent.enabled)
            }

            DevicesIntent.RefreshHostReadiness -> {
                configureHostAgent?.refreshReadiness()
            }

            DevicesIntent.DisconnectGuest -> {
                configureHostAgent?.disconnectGuest()
            }

            DevicesIntent.RotateConnectCode -> {
                updateConnectCode { rotateConnectCode?.invoke() }
            }

            is DevicesIntent.SetAllowCodeConnect -> {
                updateConnectCode { setAllowCodeConnect?.invoke(intent.allow) }
            }
        }
    }

    private suspend fun updateConnectCode(call: suspend () -> Device?) {
        reduce { it.copy(connectCodeBusy = true, issue = null) }
        try {
            val updated = call()?.withCurrentAppName()
            reduce { state ->
                if (updated == null) {
                    state.copy(connectCodeBusy = false)
                } else {
                    val replaced =
                        if (state.devices.any { it.id == updated.id }) {
                            state.devices.map { if (it.id == updated.id) updated else it }
                        } else {
                            state.devices + updated
                        }
                    state.copy(connectCodeBusy = false, devices = replaced)
                }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (_: AnkiException) {
            reduce { it.copy(connectCodeBusy = false, issue = DeviceIssue.UpdateCode) }
        }
    }

    private suspend fun performConnectByCode(intent: DevicesIntent.ConnectByCode) {
        val current = state.value
        if (current.hostStatus.hostingEnabled || current.hostStatus.activeSessionId != null) return
        val normalized = normalizeConnectCode(intent.connectCode)
        if (normalized == null) {
            reduce { it.copy(issue = DeviceIssue.InvalidCode) }
            return
        }
        reduce { it.copy(issue = null) }
        deviceConnections?.connectByCode(normalized, intent.password, intent.remember)
    }

    private fun remarksFor(list: List<Device>): Map<String, String> {
        // A heartbeat or a new connection code does not invalidate local display preferences.
        val previous = state.value
        if (previous.devices.size == list.size && list.indices.all { list[it].id == previous.devices[it].id }) return previous.remarks
        return buildMap {
            for (device in list) {
                val text = readRemark(device.id)?.trim().orEmpty()
                if (text.isNotEmpty() && validRemark(text)) put(device.id, text)
            }
        }
    }

    private suspend fun startSync() {
        if (observerJob == null) {
            observerJob =
                storeScope.launch {
                    observeDevices().collect { devices ->
                        val list = devices.map { it.withCurrentAppName() }
                        val remarks = remarksFor(list)
                        reduce { state ->
                            val keepSelected = list.firstOrNull { it.id == state.selectedDeviceId }?.id
                            state.copy(devices = list, selectedDeviceId = keepSelected ?: list.firstOrNull()?.id, remarks = remarks)
                        }
                    }
                }
        }
        if (hostObserverJob == null && observeHostStatus != null) {
            hostObserverJob =
                storeScope.launch {
                    observeHostStatus().collect { host ->
                        reduce { it.copy(hostStatus = host) }
                    }
                }
        }
        syncNow()
        if (heartbeatJob == null && heartbeatIntervalMs > 0L) {
            heartbeatJob =
                storeScope.launch {
                    while (isActive) {
                        delay(heartbeatIntervalMs)
                        runHeartbeatStep(heartbeatDevice, refreshDevices)
                    }
                }
        }
    }

    private suspend fun syncNow() {
        reduce { it.copy(loading = true, issue = null) }
        try {
            val registered = ensureCurrentDevice()
            reduce { it.copy(currentDeviceId = registered.id) }
            refreshDevices()
            reduce { it.copy(loading = false) }
        } catch (e: CancellationException) {
            throw e
        } catch (_: AnkiException) {
            reduce { it.copy(loading = false, issue = DeviceIssue.Refresh) }
        }
    }

    private suspend fun performRevoke(deviceId: String) {
        reduce { it.copy(busyDeviceId = deviceId, issue = null) }
        try {
            revokeDevice(deviceId)
            reduce { it.copy(busyDeviceId = null) }
        } catch (e: CancellationException) {
            throw e
        } catch (_: AnkiException) {
            reduce { it.copy(busyDeviceId = null, issue = DeviceIssue.Revoke) }
        }
    }

    private suspend fun performConnect(intent: DevicesIntent.ConnectDevice) {
        val current = state.value
        if (current.hostStatus.hostingEnabled || current.hostStatus.activeSessionId != null) return
        val connections = deviceConnections
        if (connections == null) {
            connectToDevice?.invoke(intent.deviceId, intent.deviceName, intent.accessPassword, current.forceRelay)
        } else {
            if (intent.displays !in 1..3) return
            if (intent.displays > 1 && current.devices.none {
                    it.id == intent.deviceId && it.online && it.platform.wireName in setOf("macos", "windows")
                }
            ) return
            val target = DeviceConnectionTarget(intent.deviceId, intent.deviceName, intent.displays)
            if (!connections.connect(
                    target,
                    intent.accessPassword,
                    intent.remember,
                    current.forceRelay,
                    intent.kind,
                )
            ) {
                updateSavedPassword(intent.deviceId)
            }
        }
    }

    private suspend fun updateSavedPassword(deviceId: String, forget: Boolean = false) {
        if (forget) deviceConnections?.forgetPassword(deviceId)
        if (state.value.selectedDeviceId != deviceId) return
        val saved = deviceConnections?.hasPassword(deviceId) == true
        reduce { if (it.selectedDeviceId == deviceId) it.copy(savedPasswordDeviceId = deviceId.takeIf { saved }) else it }
    }

    private suspend fun performSignOut() {
        heartbeatJob?.cancel()
        observerJob?.cancel()
        hostObserverJob?.cancel()
        heartbeatJob = null
        observerJob = null
        hostObserverJob = null
        logout()
        emit(DevicesEffect.SignedOut)
    }
}

private suspend fun runHeartbeatStep(heartbeatDevice: HeartbeatDeviceUseCase, refreshDevices: RefreshDevicesUseCase) {
    try {
        heartbeatDevice()
        refreshDevices()
    } catch (e: CancellationException) {
        throw e
    } catch (_: AnkiException) {
    }
}
