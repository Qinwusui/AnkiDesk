package io.github.ankidesk.data

import kotlinx.serialization.Serializable

/** Persisted client session, server endpoint, and device identity seed. */
@Serializable
data class PersistedSession(
    val serverUrl: String = DEFAULT_SERVER_URL,
    val accessToken: String? = null,
    val refreshToken: String? = null,
    val userId: String? = null,
    val userEmail: String? = null,
    val userEmailVerified: Boolean = false,
    val userLocale: String = "en",
    val currentDeviceId: String? = null,
    val deviceSeedBase64: String? = null,
    val serverExplicitlySelected: Boolean = false,
)

/** Never move an existing identity or its credentials to a different service. */
internal fun SessionStore.loadForStartup(): PersistedSession = load()

interface SessionStore {
    fun load(): PersistedSession

    fun save(session: PersistedSession)
}

class InMemorySessionStore(initial: PersistedSession = PersistedSession()) : SessionStore {
    private var current = initial

    override fun load(): PersistedSession = current

    override fun save(session: PersistedSession) {
        current = session
    }
}
