package io.github.ankidesk.domain.device

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

/** The device list in display order: online devices first, then by name without regard to case. */
class ObserveDevicesUseCase(private val repository: DeviceRepository) {
    operator fun invoke(): Flow<List<Device>> = repository.observeDevices().map { devices -> devices.sortedWith(DISPLAY_ORDER) }

    private companion object {
        val DISPLAY_ORDER: Comparator<Device> =
            compareByDescending<Device> { it.online }
                .thenBy { it.name.lowercase() }
                .thenBy { it.id }
    }
}
