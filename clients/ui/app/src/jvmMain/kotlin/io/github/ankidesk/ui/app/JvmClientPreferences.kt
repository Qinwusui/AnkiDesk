package io.github.ankidesk.ui.app

import java.security.MessageDigest
import java.util.prefs.Preferences

internal class JvmClientPreferences(private val node: Preferences = Preferences.userRoot().node("io/github/ankidesk/client-ui")) :
    ClientPreferences() {
    // Account + device preference keys may exceed the JVM Preferences key limit.
    private fun storageKey(key: String): String =
        if (key.length <= Preferences.MAX_KEY_LENGTH) key else MessageDigest.getInstance("SHA-256").digest(key.toByteArray()).toHexString()

    override fun read(key: String): String? = runCatching { node.get(storageKey(key), null) }.getOrNull()

    override fun write(key: String, value: String?) {
        runCatching {
            if (value == null) node.remove(storageKey(key)) else node.put(storageKey(key), value)
            node.flush()
        }
    }
}

internal actual fun createPlatformClientPreferences(): ClientPreferences = JvmClientPreferences()

internal actual fun defaultTrackpadInput(): Boolean = false
