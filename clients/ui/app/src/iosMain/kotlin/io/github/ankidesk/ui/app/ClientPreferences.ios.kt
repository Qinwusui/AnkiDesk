package io.github.ankidesk.ui.app

import platform.Foundation.NSUserDefaults

internal class IosClientPreferences : ClientPreferences() {
    private val prefs = NSUserDefaults.standardUserDefaults
    @kotlin.concurrent.Volatile var clipboardScope: String? = null

    override fun read(key: String): String? {
        if (key == "auto-clipboard") return clipboardScope?.let { prefs.stringForKey("ankidesk-clipboard-$it") } ?: "off"
        return prefs.stringForKey("ankidesk-ui-$key")
    }

    override fun write(key: String, value: String?) {
        val id = if (key == "auto-clipboard") "ankidesk-clipboard-${clipboardScope ?: return}" else "ankidesk-ui-$key"
        if (value == null) prefs.removeObjectForKey(id) else prefs.setObject(value, id)
    }
}

internal actual fun createPlatformClientPreferences(): ClientPreferences = IosClientPreferences()
internal actual fun defaultTrackpadInput(): Boolean = true
