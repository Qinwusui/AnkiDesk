package io.github.ankidesk.data

import android.content.Context
import kotlinx.serialization.json.Json

private const val PREFS_NAME = "ankidesk_session"
private const val KEY_PAYLOAD = "session_json"

private val ANDROID_SESSION_JSON =
    Json {
        ignoreUnknownKeys = true
        encodeDefaults = true
    }

class AndroidSessionStore(context: Context) : SessionStore {
    private val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    override fun load(): PersistedSession {
        val raw = prefs.getString(KEY_PAYLOAD, null) ?: return PersistedSession()
        return runCatching {
            ANDROID_SESSION_JSON.decodeFromString<PersistedSession>(raw)
        }.getOrDefault(PersistedSession())
    }

    override fun save(session: PersistedSession) {
        prefs.edit().putString(KEY_PAYLOAD, ANDROID_SESSION_JSON.encodeToString(session)).apply()
    }
}
