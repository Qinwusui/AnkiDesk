package io.github.ankidesk.feature.devices

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.auth.LogoutUseCase
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.DeviceRepository
import io.github.ankidesk.domain.device.EnsureCurrentDeviceUseCase
import io.github.ankidesk.domain.device.HeartbeatDeviceUseCase
import io.github.ankidesk.domain.device.ObserveDevicesUseCase
import io.github.ankidesk.domain.device.RefreshDevicesUseCase
import io.github.ankidesk.domain.device.RevokeDeviceUseCase
import io.github.ankidesk.domain.device.RotateConnectCodeUseCase
import io.github.ankidesk.domain.device.SetAllowCodeConnectUseCase
import io.github.ankidesk.domain.session.ConfigureHostAgentUseCase
import io.github.ankidesk.domain.session.ConnectToDeviceUseCase
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.ObserveHostStatusUseCase
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionState
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

private class FakeDevicesRepo : DeviceRepository {
    val flow = MutableStateFlow<List<Device>>(emptyList())
    var heartbeatCalls = 0
    val mac = Device("d1", "Mac mini", DevicePlatform.MacOs, online = true, lastSeenAt = null)
    val win = Device("d2", "Windows VM", DevicePlatform.Windows, online = false, lastSeenAt = null)

    override fun observeDevices(): Flow<List<Device>> = flow

    override suspend fun refreshDevices() {
        flow.value = listOf(win, mac)
    }

    override suspend fun ensureCurrentDeviceRegistered(): Device = mac

    override suspend fun sendHeartbeat() {
        heartbeatCalls++
    }

    override suspend fun markCurrentDeviceOffline() = Unit

    override suspend fun revokeDevice(deviceId: String) {
        flow.value = flow.value.filterNot { it.id == deviceId }
    }

    override suspend fun rotateConnectCode(): Device =
        mac.copy(connectCode = "987654321", allowCodeConnect = true).also { updated ->
            flow.value = flow.value.map { if (it.id == updated.id) updated else it }
        }

    override suspend fun setAllowCodeConnect(allow: Boolean): Device =
        mac.copy(connectCode = "987654321", allowCodeConnect = allow).also { updated ->
            flow.value = flow.value.map { if (it.id == updated.id) updated else it }
        }
}

private class StubLogoutAuthRepo : AuthRepository {
    var loggedOut = false

    override fun observeSession(): Flow<SessionState> = MutableStateFlow(SessionState.SignedOut("http://localhost"))

    override suspend fun register(email: String, password: String, locale: String, captchaToken: String?) = Unit

    override suspend fun verifyEmail(email: String, code: String): AccountUser = AccountUser("u1", email, true, "en")

    override suspend fun login(email: String, password: String): AccountUser = AccountUser("u1", email, true, "en")

    override suspend fun logout() {
        loggedOut = true
    }

    override suspend fun setServerUrl(serverUrl: String) = Unit
}

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class DevicesStoreTest {
    @Test
    fun normalizesOnlyLegacyDesktopDefaults() {
        val repo = FakeDevicesRepo()
        assertEquals("AnkiDesk", repo.mac.copy(name = "AnkiDesk Native").withCurrentAppName().name)
        assertEquals("AnkiDesk", repo.win.copy(name = "AnkiDesk Community Preview").withCurrentAppName().name)
        assertEquals(repo.mac, repo.mac.withCurrentAppName())
        val phone = repo.mac.copy(platform = DevicePlatform.Android, name = "AnkiDesk Native")
        assertEquals(phone, phone.withCurrentAppName())
    }

    @Test
    fun deviceRemarksAreLocalAndFollowTheIdAcrossRefreshAndCodeRotation() =
        runTest {
            val repo = FakeDevicesRepo()
            val saved = mutableMapOf("d2" to "Work")
            val store =
                DevicesStore(
                    AccountUser("u1", "a@b.c", true, "en"),
                    "d1",
                    ObserveDevicesUseCase(repo),
                    EnsureCurrentDeviceUseCase(repo),
                    RefreshDevicesUseCase(repo),
                    HeartbeatDeviceUseCase(repo),
                    RevokeDeviceUseCase(repo),
                    LogoutUseCase(StubLogoutAuthRepo()),
                    readRemark = saved::get,
                    writeRemark = { id, text -> if (text == null) saved.remove(id) else saved[id] = text },
                    scope = backgroundScope,
                )
            store.dispatch(DevicesIntent.Start)
            runCurrent()
            assertEquals("Work", store.state.value.displayName(repo.win))
            store.dispatch(DevicesIntent.SetDeviceRemark("d1", "  书房  "))
            store.dispatch(DevicesIntent.SetDeviceRemark("d2", " "))
            store.dispatch(DevicesIntent.SetDeviceRemark("unknown", "not a device"))
            store.dispatch(DevicesIntent.SetDeviceRemark("d1", "bad\ninput"))
            store.dispatch(DevicesIntent.SetDeviceRemark("d1", "x".repeat(41)))
            runCurrent()
            assertEquals(mapOf("d1" to "书房"), saved)
            assertEquals(repo.win.name, store.state.value.displayName(repo.win))
            repo.flow.value = listOf(repo.mac.copy(connectCode = "123456789"), repo.win.copy(name = repo.mac.name))
            runCurrent()
            val refreshed = store.state.value
            assertEquals(listOf("书房", "Mac mini"), refreshed.devices.map(refreshed::displayName))
            assertTrue(refreshed.devices.all { it.name == "Mac mini" })
            store.close()
        }

    @Test
    fun closingDestinationStopsObserversAndIgnoresStaleIntents() =
        runTest {
            val repo = FakeDevicesRepo()
            val auth = StubLogoutAuthRepo()
            val store =
                DevicesStore(
                    AccountUser("u1", "a@b.c", true, "en"),
                    "d1",
                    ObserveDevicesUseCase(repo),
                    EnsureCurrentDeviceUseCase(repo),
                    RefreshDevicesUseCase(repo),
                    HeartbeatDeviceUseCase(repo),
                    RevokeDeviceUseCase(repo),
                    LogoutUseCase(auth),
                    heartbeatIntervalMs = 100,
                    scope = backgroundScope,
                )
            store.dispatch(DevicesIntent.Start)
            runCurrent()
            assertEquals(1, repo.flow.subscriptionCount.value)
            advanceTimeBy(101)
            runCurrent()
            assertEquals(1, repo.heartbeatCalls)
            store.close()
            store.dispatch(DevicesIntent.SetViewMode(DevicesViewMode.Cards))
            runCurrent()
            assertEquals(0, repo.flow.subscriptionCount.value)
            assertEquals(DevicesViewMode.List, store.state.value.viewMode)
            advanceTimeBy(400)
            runCurrent()
            assertEquals(1, repo.heartbeatCalls)
            assertTrue(backgroundScope.isActive)
        }

    @Test
    fun startRegistersDeviceSortsOnlineFirstAndSupportsViewModeAndRevoke() =
        runTest {
            val deviceRepo = FakeDevicesRepo()
            val authRepo = StubLogoutAuthRepo()
            val store =
                DevicesStore(
                    user = AccountUser("u1", "a@b.c", true, "en"),
                    initialCurrentDeviceId = null,
                    observeDevices = ObserveDevicesUseCase(deviceRepo),
                    ensureCurrentDevice = EnsureCurrentDeviceUseCase(deviceRepo),
                    refreshDevices = RefreshDevicesUseCase(deviceRepo),
                    heartbeatDevice = HeartbeatDeviceUseCase(deviceRepo),
                    revokeDevice = RevokeDeviceUseCase(deviceRepo),
                    logout = LogoutUseCase(authRepo),
                    heartbeatIntervalMs = 0L,
                    scope = backgroundScope,
                )

            store.dispatch(DevicesIntent.Start)
            val started = store.state.first { it.currentDeviceId == "d1" && it.devices.size == 2 }
            assertEquals(listOf("d1", "d2"), started.devices.map { it.id })

            store.dispatch(DevicesIntent.SetViewMode(DevicesViewMode.Cards))
            assertEquals(DevicesViewMode.Cards, store.state.first { it.viewMode == DevicesViewMode.Cards }.viewMode)

            store.dispatch(DevicesIntent.RevokeDevice("d2"))
            assertEquals(
                listOf("d1"),
                store.state
                    .first { it.devices.size == 1 }
                    .devices
                    .map { it.id },
            )

            store.dispatch(DevicesIntent.SignOut)
            assertEquals(DevicesEffect.SignedOut, store.effects.first())
            assertEquals(true, authRepo.loggedOut)
        }

    @Test
    fun hostingMustEndBeforeOutgoingConnect() =
        runTest {
            val deviceRepo = FakeDevicesRepo()
            val authRepo = StubLogoutAuthRepo()
            val fakeHost = FakeHostAgentController()
            val fakeCtrl = FakeRemoteControlController()
            val store =
                DevicesStore(
                    user = AccountUser("u1", "a@b.c", true, "en"),
                    initialCurrentDeviceId = "d1",
                    observeDevices = ObserveDevicesUseCase(deviceRepo),
                    ensureCurrentDevice = EnsureCurrentDeviceUseCase(deviceRepo),
                    refreshDevices = RefreshDevicesUseCase(deviceRepo),
                    heartbeatDevice = HeartbeatDeviceUseCase(deviceRepo),
                    revokeDevice = RevokeDeviceUseCase(deviceRepo),
                    logout = LogoutUseCase(authRepo),
                    observeHostStatus = ObserveHostStatusUseCase(fakeHost),
                    configureHostAgent = ConfigureHostAgentUseCase(fakeHost),
                    connectToDevice = ConnectToDeviceUseCase(fakeCtrl),
                    canHostLocally = true,
                    heartbeatIntervalMs = 0L,
                    scope = backgroundScope,
                )

            store.dispatch(DevicesIntent.Start)
            store.dispatch(DevicesIntent.SaveHostPassword("pass123"))
            store.dispatch(DevicesIntent.SetHostingEnabled(true))
            val hosted = store.state.first { it.hostStatus.hasAccessPassword && it.hostStatus.hostingEnabled }
            assertTrue(hosted.canHostLocally)

            store.dispatch(DevicesIntent.SetForceRelay(true))
            store.dispatch(DevicesIntent.ConnectDevice("d2", "Windows VM", "pass123"))
            testScheduler.runCurrent()
            assertEquals(null, fakeCtrl.lastConnect)
            store.dispatch(DevicesIntent.SetHostingEnabled(false))
            store.state.first { !it.hostStatus.hostingEnabled }
            store.dispatch(DevicesIntent.ConnectDevice("d2", "Windows VM", "pass123"))
            testScheduler.runCurrent()
            assertEquals("d2" to true, fakeCtrl.lastConnect)
        }

    @Test
    fun connectByCodeAndConnectCodeSettingsWork() =
        runTest {
            val deviceRepo = FakeDevicesRepo()
            val authRepo = StubLogoutAuthRepo()
            var connectedCode: Triple<String, String, Boolean>? = null
            val connections =
                object : DeviceConnections {
                    override val canRememberPassword = false

                    override suspend fun hasPassword(deviceId: String) = false

                    override suspend fun forgetPassword(deviceId: String) = Unit

                    override suspend fun connect(
                        target: DeviceConnectionTarget,
                        password: String,
                        remember: Boolean,
                        forceRelay: Boolean,
                        kind: io.github.ankidesk.domain.session.ConnectionPasswordKind,
                    ) = false

                    override suspend fun connectByCode(
                        connectCode: String,
                        password: String,
                        remember: Boolean,
                        knownPeerDeviceId: String,
                    ): Boolean {
                        connectedCode = Triple(connectCode, password, remember)
                        return true
                    }
                }
            val store =
                DevicesStore(
                    user = AccountUser("u1", "a@b.c", true, "en"),
                    initialCurrentDeviceId = "d1",
                    observeDevices = ObserveDevicesUseCase(deviceRepo),
                    ensureCurrentDevice = EnsureCurrentDeviceUseCase(deviceRepo),
                    refreshDevices = RefreshDevicesUseCase(deviceRepo),
                    heartbeatDevice = HeartbeatDeviceUseCase(deviceRepo),
                    revokeDevice = RevokeDeviceUseCase(deviceRepo),
                    logout = LogoutUseCase(authRepo),
                    deviceConnections = connections,
                    rotateConnectCode = RotateConnectCodeUseCase(deviceRepo),
                    setAllowCodeConnect = SetAllowCodeConnectUseCase(deviceRepo),
                    heartbeatIntervalMs = 0L,
                    scope = backgroundScope,
                )
            store.dispatch(DevicesIntent.Start)
            runCurrent()
            store.dispatch(DevicesIntent.ConnectByCode("012345678", ""))
            runCurrent()
            assertEquals(null, connectedCode)
            assertTrue(store.state.value.issue != null)

            store.dispatch(DevicesIntent.ConnectByCode("123 456 789", "secret1"))
            runCurrent()
            assertEquals(Triple("123456789", "secret1", false), connectedCode)
            assertEquals(null, store.state.value.issue)

            store.dispatch(DevicesIntent.RotateConnectCode)
            runCurrent()
            assertEquals("987654321", store.state.value.currentDevice?.connectCode)

            store.dispatch(DevicesIntent.SetAllowCodeConnect(false))
            runCurrent()
            assertEquals(false, store.state.value.currentDevice?.allowCodeConnect)
        }
}

private class FakeHostAgentController : HostAgentController {
    override val hostStatus = MutableStateFlow(HostAgentStatus())

    override fun setAccessPassword(password: String) {
        hostStatus.value = hostStatus.value.copy(hasAccessPassword = password.isNotEmpty())
    }

    override fun setHostingEnabled(enabled: Boolean) {
        hostStatus.value = hostStatus.value.copy(hostingEnabled = enabled)
    }

    override fun refreshHostReadiness() = Unit

    override suspend fun disconnectActiveGuest() = Unit
}

private class FakeRemoteControlController : RemoteControlController {
    override val sessionState = MutableStateFlow(RemoteSessionState())
    var lastConnect: Pair<String, Boolean>? = null

    override suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) {
        lastConnect = targetDeviceId to forceRelay
    }

    override fun sendInput(command: RemoteInputCommand) = Unit

    override suspend fun disconnect(reason: String) = Unit
}
