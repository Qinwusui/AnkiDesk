package io.github.ankidesk.database

import androidx.room3.Entity
import androidx.room3.PrimaryKey
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import kotlin.time.Instant

/** A cached row of the account's device list. Times are milliseconds since the Unix epoch. */
@Entity(tableName = "devices")
data class DeviceEntity(
    @PrimaryKey val id: String,
    val name: String,
    val platform: String,
    val online: Boolean,
    val lastSeenAtEpochMs: Long?,
    val cachedAtEpochMs: Long,
    val connectCode: String = "",
    val allowCodeConnect: Boolean = true,
)

/** Returns null for a row whose platform this version of the app does not know. */
internal fun DeviceEntity.toDomainOrNull(): Device? {
    val knownPlatform = DevicePlatform.fromWireName(platform) ?: return null
    return Device(
        id = id,
        name = name,
        platform = knownPlatform,
        online = online,
        lastSeenAt = lastSeenAtEpochMs?.let(Instant::fromEpochMilliseconds),
        connectCode = connectCode,
        allowCodeConnect = allowCodeConnect,
    )
}

internal fun Device.toEntity(cachedAt: Instant) =
    DeviceEntity(
        id = id,
        name = name,
        platform = platform.wireName,
        online = online,
        lastSeenAtEpochMs = lastSeenAt?.toEpochMilliseconds(),
        cachedAtEpochMs = cachedAt.toEpochMilliseconds(),
        connectCode = connectCode,
        allowCodeConnect = allowCodeConnect,
    )
