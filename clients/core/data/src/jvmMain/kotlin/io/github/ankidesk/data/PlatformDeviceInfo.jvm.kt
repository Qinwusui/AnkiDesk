package io.github.ankidesk.data

import io.github.ankidesk.domain.device.DevicePlatform
import java.net.InetAddress

actual fun defaultDeviceName(): String =
    runCatching { InetAddress.getLocalHost().hostName }
        .getOrNull()
        ?.takeIf { it.isNotBlank() }
        ?: "AnkiDesk Desktop"

actual fun currentDevicePlatform(): DevicePlatform {
    val os = System.getProperty("os.name").orEmpty().lowercase()
    return when {
        os.contains("mac") -> DevicePlatform.MacOs
        os.contains("win") -> DevicePlatform.Windows
        else -> DevicePlatform.Linux
    }
}
