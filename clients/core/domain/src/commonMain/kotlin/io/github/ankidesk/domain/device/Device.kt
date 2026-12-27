package io.github.ankidesk.domain.device

import kotlin.time.Instant

/** A device registered under the signed-in account. */
data class Device(
    val id: String,
    val name: String,
    val platform: DevicePlatform,
    val online: Boolean,
    val lastSeenAt: Instant?,
    val connectCode: String = "",
    val allowCodeConnect: Boolean = true,
)

private const val CONNECT_CODE_LENGTH = 9

/** Normalizes a 9-digit connect code (leading digit 1–9), stripping spaces and hyphens. */
fun normalizeConnectCode(raw: String): String? {
    val digits = raw.filterNot { it.isWhitespace() || it == '-' }
    return digits.takeIf { it.length == CONNECT_CODE_LENGTH && it[0] in '1'..'9' && it.all(Char::isDigit) }
}

/** Formats a 9-digit connect code as `123 456 789`. */
fun formatConnectCode(raw: String): String {
    val digits = raw.filter(Char::isDigit)
    return if (digits.length == CONNECT_CODE_LENGTH) {
        "${digits.substring(0, 3)} ${digits.substring(3, 6)} ${digits.substring(6, 9)}"
    } else {
        digits
    }
}

/** The operating system of a device. [wireName] is the value the server uses. */
enum class DevicePlatform(val wireName: String) {
    MacOs("macos"),
    Windows("windows"),
    Linux("linux"),
    Android("android"),
    Ios("ios"),
    ;

    /** iOS devices can control other devices but cannot be controlled. */
    val canBeControlled: Boolean get() = this != Ios

    companion object {
        fun fromWireName(name: String): DevicePlatform? = entries.firstOrNull { it.wireName == name }
    }
}
