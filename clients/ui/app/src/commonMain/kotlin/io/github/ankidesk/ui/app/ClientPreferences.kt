package io.github.ankidesk.ui.app

import io.github.ankidesk.domain.session.TrackpadSensitivity

private val QUALITY_PRESETS = setOf("smart", "smooth", "detail")
private val ORIENTATION_MODES = setOf("auto_landscape", "landscape", "portrait", "sensor")
private val SCALE_MODES = setOf("fit", "fill", "one_to_one")

/** Nonsecret choices live separately from authentication and are updated one key at a time. */
abstract class ClientPreferences {
    protected abstract fun read(key: String): String?

    protected abstract fun write(key: String, value: String?)

    internal fun deviceRemark(server: String, user: String, device: String): String? =
        read("device-remark-${connectionPasswordScope(server, user, device)}")

    internal fun setDeviceRemark(server: String, user: String, device: String, value: String?) =
        write("device-remark-${connectionPasswordScope(server, user, device)}", value)

    var autoClipboard: Boolean
        get() = read("auto-clipboard") != "off"
        set(value) = write("auto-clipboard", if (value) "on" else "off")

    var qualityPreset: String
        get() = read("quality-preset")?.takeIf { it in QUALITY_PRESETS } ?: "smart"
        set(value) = write("quality-preset", value.takeIf { it in QUALITY_PRESETS } ?: "smart")

    var customDownloadUri: String?
        get() = read("custom-download-uri")?.takeIf(String::isNotBlank)
        set(value) = write("custom-download-uri", value?.takeIf(String::isNotBlank))

    var orientationLock: String
        get() = read("orientation-lock")?.takeIf { it in ORIENTATION_MODES } ?: "auto_landscape"
        set(value) = write("orientation-lock", value.takeIf { it in ORIENTATION_MODES } ?: "auto_landscape")

    var displayScaleMode: String
        get() = read("display-scale-mode")?.takeIf { it in SCALE_MODES } ?: "fit"
        set(value) = write("display-scale-mode", value.takeIf { it in SCALE_MODES } ?: "fit")

    var trackpad: Boolean?
        get() =
            when (read("input-mode")) {
                "trackpad" -> true
                "direct" -> false
                else -> null
            }
        set(value) = write("input-mode", value?.let { if (it) "trackpad" else "direct" })
    var trackpadSensitivity: Int
        get() = read("trackpad-sensitivity")?.toIntOrNull()?.let(TrackpadSensitivity::clamp) ?: TrackpadSensitivity.DEFAULT_PERCENT
        set(value) = write("trackpad-sensitivity", TrackpadSensitivity.clamp(value).toString())

    var language: String?
        get() = read("language")?.takeIf { it == "zh" || it == "en" }
        set(value) = write("language", value)
    var theme: String?
        get() = read("theme")?.takeIf { it == "dark" || it == "light" }
        set(value) = write("theme", value)
}

internal expect fun createPlatformClientPreferences(): ClientPreferences

internal expect fun defaultTrackpadInput(): Boolean
