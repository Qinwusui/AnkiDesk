package io.github.ankidesk.database

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import io.github.ankidesk.domain.device.Device
import kotlin.time.Instant

/** The locally cached device list, in terms of domain objects. */
class DeviceCache(database: AnkiDatabase) {
    private val dao = database.deviceDao()

    /** Emits the cached devices ordered by name, and again after every change. */
    fun observe(): Flow<List<Device>> = dao.observeAll().map { rows -> rows.mapNotNull { it.toDomainOrNull() } }

    /** Replaces the cache with [devices], as fetched from the server at [fetchedAt]. */
    suspend fun replaceAll(devices: List<Device>, fetchedAt: Instant) {
        dao.replaceAll(devices.map { it.toEntity(fetchedAt) })
    }

    suspend fun updateOnline(deviceId: String, online: Boolean) {
        dao.updateOnline(deviceId, online)
    }

    suspend fun clear() {
        dao.clear()
    }
}
