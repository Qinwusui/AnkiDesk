package io.github.ankidesk.database

import androidx.room3.Dao
import androidx.room3.Query
import androidx.room3.Transaction
import androidx.room3.Upsert
import kotlinx.coroutines.flow.Flow

@Dao
interface DeviceDao {
    @Query("SELECT * FROM devices ORDER BY name, id")
    fun observeAll(): Flow<List<DeviceEntity>>

    @Upsert
    suspend fun upsertAll(devices: List<DeviceEntity>)

    @Query("DELETE FROM devices WHERE id NOT IN (:keepIds)")
    suspend fun deleteAllExcept(keepIds: List<String>)

    @Query("UPDATE devices SET online = :online WHERE id = :deviceId")
    suspend fun updateOnline(deviceId: String, online: Boolean)

    @Query("DELETE FROM devices")
    suspend fun clear()

    /** Makes the table hold exactly [devices]. */
    @Transaction
    suspend fun replaceAll(devices: List<DeviceEntity>) {
        upsertAll(devices)
        deleteAllExcept(devices.map { it.id })
    }
}
