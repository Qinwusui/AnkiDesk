package io.github.ankidesk.ui.app

import android.content.Context

private class AndroidClientPreferences(context: Context) : ClientPreferences() {
    private val prefs = context.applicationContext.getSharedPreferences("ankidesk_client_ui", Context.MODE_PRIVATE)

    override fun read(key: String): String? = runCatching { prefs.getString(key, null) }.getOrNull()

    override fun write(key: String, value: String?) {
        prefs.edit().putString(key, value).apply()
    }
}

internal actual fun createPlatformClientPreferences(): ClientPreferences = AndroidClientPreferences(AndroidAppContext.requireContext())

internal actual fun defaultTrackpadInput(): Boolean = true
