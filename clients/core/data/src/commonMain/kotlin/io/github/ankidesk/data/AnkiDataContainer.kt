package io.github.ankidesk.data

import io.ktor.client.HttpClient
import io.ktor.client.engine.HttpClientEngine
import io.github.ankidesk.crypto.Ed25519KeyPair
import io.github.ankidesk.database.AnkiDatabase
import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.DeviceRepository

/** Wired repositories and HTTP client lifecycle owned by `:core:data`. */
class AnkiDataContainer(
    database: AnkiDatabase,
    private val sessionStore: SessionStore,
    engine: HttpClientEngine? = null,
    deviceNameProvider: () -> String = ::defaultDeviceName,
    platformProvider: () -> DevicePlatform = ::currentDevicePlatform,
    proxyStore: ProxyStore = InMemoryProxyStore(),
) {
    val proxyManager: ProxyManager =
        if (engine != null) {
            ProxyManager(store = proxyStore, engineFactory = { engine })
        } else {
            ProxyManager(store = proxyStore)
        }
    val httpClient: HttpClient get() = proxyManager.currentHttpClient
    private val apiClient =
        AnkiApiClient(
            httpProvider = { proxyManager.currentHttpClient },
            effectiveProxy = proxyManager::effectiveProxy,
            onProxyFailure = proxyManager::reportRuntimeFailure,
        )
    val deviceCache = DeviceCache(database)
    private val defaultAuthRepo = DefaultAuthRepository(apiClient, sessionStore, deviceCache)
    private val defaultDeviceRepo =
        DefaultDeviceRepository(
            api = apiClient,
            authRepository = defaultAuthRepo,
            sessionStore = sessionStore,
            deviceCache = deviceCache,
            deviceNameProvider = deviceNameProvider,
            platformProvider = platformProvider,
        )

    val authRepository: AuthRepository = defaultAuthRepo
    val deviceRepository: DeviceRepository = defaultDeviceRepo

    suspend fun currentAccessOrRefresh(): Pair<String, String> = defaultAuthRepo.tokenForSession(null)

    suspend fun refreshAccessToken(failedAccessToken: String): String = defaultAuthRepo.tokenForSession(failedAccessToken).second

    suspend fun currentDeviceKeyPair(): Ed25519KeyPair = defaultDeviceRepo.currentOrCreateDeviceKeyPair()

    val currentAuthenticationEpoch: Long get() = defaultAuthRepo.currentAuthenticationEpoch

    suspend fun invalidateLocalSession(expectedEpoch: Long, isConnectionCurrent: () -> Boolean): Boolean =
        defaultAuthRepo.invalidateLocalSession(expectedEpoch, isConnectionCurrent)

    fun currentDeviceId(): String? = sessionStore.load().currentDeviceId

    fun currentServerUrl(): String = sessionStore.loadForStartup().serverUrl

    fun close() {
        proxyManager.close()
    }
}
