package io.github.ankidesk.domain.device

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import kotlin.test.Test
import kotlin.test.assertEquals

private class FakeDeviceRepository(initial: List<Device>) : DeviceRepository {
    val devices = MutableStateFlow(initial)

    override fun observeDevices(): Flow<List<Device>> = devices

    override suspend fun refreshDevices() = Unit

    override suspend fun ensureCurrentDeviceRegistered(): Device = devices.value.first()

    override suspend fun sendHeartbeat() = Unit

    override suspend fun markCurrentDeviceOffline() = Unit

    override suspend fun revokeDevice(deviceId: String) {
        devices.value = devices.value.filterNot { it.id == deviceId }
    }
}

class ObserveDevicesUseCaseTest {
    private fun device(id: String, name: String, online: Boolean) = Device(id, name, DevicePlatform.Linux, online, lastSeenAt = null)

    @Test
    fun onlineDevicesComeFirstThenByNameIgnoringCase() =
        runTest {
            val repository =
                FakeDeviceRepository(
                    listOf(
                        device("1", "zeta", online = false),
                        device("2", "Beta", online = true),
                        device("3", "alpha", online = false),
                        device("4", "alpha", online = true),
                    ),
                )
            val ids = ObserveDevicesUseCase(repository)().first().map { it.id }
            assertEquals(listOf("4", "2", "3", "1"), ids)
        }

    @Test
    fun devicesWithTheSameNameAndStateAreOrderedById() =
        runTest {
            val repository = FakeDeviceRepository(listOf(device("b", "pc", online = true), device("a", "pc", online = true)))
            assertEquals(listOf("a", "b"), ObserveDevicesUseCase(repository)().first().map { it.id })
        }

    @Test
    fun reflectsTheLatestRepositoryContent() =
        runTest {
            val repository = FakeDeviceRepository(emptyList())
            val observe = ObserveDevicesUseCase(repository)
            assertEquals(emptyList(), observe().first())
            repository.devices.value = listOf(device("1", "pc", online = true))
            assertEquals(listOf("1"), observe().first().map { it.id })
        }
}
