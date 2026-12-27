package io.github.ankidesk.data

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import io.github.ankidesk.crypto.Ed25519
import io.github.ankidesk.crypto.Ed25519KeyPair
import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.DeviceRepository
import kotlin.io.encoding.Base64
import kotlin.time.Clock
import kotlin.time.Instant

class DefaultDeviceRepository internal constructor(
    private val api: AnkiApiClient,
    private val authRepository: DefaultAuthRepository,
    private val sessionStore: SessionStore,
    private val deviceCache: DeviceCache,
    private val deviceNameProvider: () -> String = ::defaultDeviceName,
    private val platformProvider: () -> DevicePlatform = ::currentDevicePlatform,
) : DeviceRepository {
    private val registerMutex = Mutex()

    override fun observeDevices(): Flow<List<Device>> = deviceCache.observe()

    override suspend fun refreshDevices() {
        val dtos = authRepository.withAuthenticated { serverUrl, token -> api.listDevices(serverUrl, token) }
        val devices = dtos.mapNotNull { it.toDomainOrNull() }
        deviceCache.replaceAll(devices, Clock.System.now())
    }

    override suspend fun ensureCurrentDeviceRegistered(): Device =
        registerMutex.withLock {
            val epoch = authRepository.currentAuthenticationEpoch
            val publicKeyB64 = ensureDevicePublicKeyBase64()
            val req =
                RegisterDeviceRequestDto(
                    name = deviceNameProvider(),
                    platform = platformProvider().wireName,
                    publicKey = publicKeyB64,
                )
            val registered =
                authRepository
                    .withAuthenticated { serverUrl, token -> api.registerDevice(serverUrl, token, req) }
                    .toDomainOrNull()
                    ?: throw AnkiException(AnkiError.Server("invalid device payload returned by server"))
            authRepository.updateCurrentDeviceId(registered.id, epoch)
            registered
        }

    override suspend fun sendHeartbeat() {
        val deviceId = sessionStore.load().currentDeviceId
        if (deviceId.isNullOrBlank()) {
            ensureCurrentDeviceRegistered()
            return
        }
        try {
            authRepository.withAuthenticated { serverUrl, token ->
                api.heartbeatDevice(serverUrl, token, deviceId)
            }
        } catch (e: AnkiException) {
            if (e.error != AnkiError.DeviceNotFound) throw e
            ensureCurrentDeviceRegistered()
        }
    }

    override suspend fun markCurrentDeviceOffline() {
        val deviceId = sessionStore.load().currentDeviceId ?: return
        authRepository.withAuthenticated { serverUrl, token ->
            api.offlineDevice(serverUrl, token, deviceId)
        }
    }

    override suspend fun revokeDevice(deviceId: String) {
        authRepository.withAuthenticated { serverUrl, token ->
            api.revokeDevice(serverUrl, token, deviceId)
        }
        if (sessionStore.load().currentDeviceId == deviceId) {
            authRepository.updateCurrentDeviceId(null)
        }
        refreshDevices()
    }

    override suspend fun rotateConnectCode(): Device {
        val deviceId = sessionStore.load().currentDeviceId ?: ensureCurrentDeviceRegistered().id
        val updated =
            authRepository
                .withAuthenticated { serverUrl, token -> api.rotateConnectCode(serverUrl, token, deviceId) }
                .toDomainOrNull()
                ?: throw AnkiException(AnkiError.Server("invalid device payload returned by server"))
        refreshDevices()
        return updated
    }

    override suspend fun setAllowCodeConnect(allow: Boolean): Device {
        val deviceId = sessionStore.load().currentDeviceId ?: ensureCurrentDeviceRegistered().id
        val updated =
            authRepository
                .withAuthenticated { serverUrl, token -> api.setAllowCodeConnect(serverUrl, token, deviceId, allow) }
                .toDomainOrNull()
                ?: throw AnkiException(AnkiError.Server("invalid device payload returned by server"))
        refreshDevices()
        return updated
    }

    suspend fun currentOrCreateDeviceKeyPair(): Ed25519KeyPair =
        authRepository.withSessionMutation {
            val persisted = sessionStore.load()
            val existingSeed = persisted.deviceSeedBase64?.let { runCatching { Base64.decode(it) }.getOrNull() }
            if (existingSeed != null && existingSeed.size == Ed25519.SEED_SIZE) {
                Ed25519.keyPairFromSeed(existingSeed)
            } else {
                val created = Ed25519.generateKeyPair()
                sessionStore.save(persisted.copy(deviceSeedBase64 = Base64.encode(created.seed)))
                created
            }
        }

    private suspend fun ensureDevicePublicKeyBase64(): String = Base64.encode(currentOrCreateDeviceKeyPair().publicKey)

    private fun DeviceDto.toDomainOrNull(): Device? {
        val mappedPlatform = DevicePlatform.fromWireName(platform) ?: return null
        val parsedSeen = lastSeenAt?.let { runCatching { Instant.parse(it) }.getOrNull() }
        return Device(
            id = id,
            name = name,
            platform = mappedPlatform,
            online = online,
            lastSeenAt = parsedSeen,
            connectCode = connectCode,
            allowCodeConnect = allowCodeConnect,
        )
    }
}
