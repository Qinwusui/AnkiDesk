package io.github.ankidesk.ui.app

import platform.Foundation.NSUserDefaults

private class IosClientPreferences : ClientPreferences() {
    private val prefs = NSUserDefaults.standardUserDefaults

    override fun read(key: String): String? = prefs.stringForKey("ankidesk-ui-$key")

    override fun write(key: String, value: String?) {
        if (value == null) prefs.removeObjectForKey("ankidesk-ui-$key") else prefs.setObject(value, forKey = "ankidesk-ui-$key")
    }
}

internal actual fun createPlatformClientPreferences(): ClientPreferences = IosClientPreferences()

internal actual fun defaultTrackpadInput(): Boolean = true
