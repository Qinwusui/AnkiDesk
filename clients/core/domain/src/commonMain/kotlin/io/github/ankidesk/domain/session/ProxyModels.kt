package io.github.ankidesk.domain.session

enum class ProxyMode(val wire: String) {
    Direct("direct"),
    System("system"),
    Http("http"),
    Socks5("socks5"),
    ;

    val isManual: Boolean get() = this == Http || this == Socks5

    companion object {
        fun fromWire(raw: String?): ProxyMode =
            when (raw?.lowercase()) {
                "system" -> System
                "http" -> Http
                "socks5", "socks5h" -> Socks5
                else -> Direct
            }
    }
}

data class ProxyConfig(
    val mode: ProxyMode = ProxyMode.Direct,
    val host: String = "",
    val port: Int = 0,
    val username: String = "",
    val password: String = "",
    val hasPassword: Boolean = false,
) {
    fun redacted(): ProxyConfig = copy(password = "")

    fun draftKey(keepSavedPassword: Boolean): String {
        val passTag =
            when {
                password.isNotEmpty() -> "N:${password.hashCode()}:${password.length}"
                keepSavedPassword -> "KEEP"
                else -> "NONE"
            }
        return "${mode.wire}|${host.trim()}|$port|$username|$passTag"
    }
}

data class EffectiveProxy(
    val mode: ProxyMode = ProxyMode.Direct,
    val host: String = "",
    val port: Int = 0,
    val username: String = "",
    val password: String = "",
) {
    val isManualActive: Boolean get() = (mode == ProxyMode.Http || mode == ProxyMode.Socks5) && host.isNotBlank() && port in 1..65535
    val isNonDirect: Boolean get() = mode != ProxyMode.Direct
}

data class ProxyTestResult(
    val controlOk: Boolean,
    val controlMs: Int = 0,
    val controlError: String? = null,
    val relayOk: Boolean = false,
    val relayMs: Int = 0,
    val relayError: String? = null,
)

data class ProxyRuntimeState(
    val saved: ProxyConfig = ProxyConfig(),
    val degraded: Boolean = false,
    val degradedReason: String? = null,
    val testing: Boolean = false,
    val testSeq: Int = 0,
    val lastTestResult: ProxyTestResult? = null,
    val lastTestKey: String? = null,
) {
    val effectiveMode: ProxyMode get() = if (degraded) ProxyMode.Direct else saved.mode
}

class ProxyFailureException(val reason: String, cause: Throwable? = null) : Exception(reason, cause)

object ProxyUriParser {
    private const val MAX_URI_LENGTH = 1024
    private const val MAX_HOST_LENGTH = 253
    private const val MAX_CRED_LENGTH = 256
    private const val MAX_PORT = 65535

    fun validHost(host: String): Boolean =
        host.isNotEmpty() &&
            host.length <= MAX_HOST_LENGTH &&
            host.none { it.code <= 32 || it.code >= 127 || it == '/' || it == '\\' || it == '@' || it == '?' || it == '#' }

    fun validCred(value: String): Boolean =
        value.length <= MAX_CRED_LENGTH && value.none { it == '\u0000' || it == '\r' || it == '\n' }

    fun parse(raw: String, fallbackMode: ProxyMode = ProxyMode.Http): ProxyConfig? {
        var s = raw.trim()
        if (s.isEmpty() || s.length > MAX_URI_LENGTH || s.any { it == '\u0000' || it == '\r' || it == '\n' }) {
            return null
        }
        var mode = if (fallbackMode == ProxyMode.Socks5) ProxyMode.Socks5 else ProxyMode.Http
        val schemeIdx = s.indexOf("://")
        if (schemeIdx >= 0) {
            val scheme = s.substring(0, schemeIdx).lowercase()
            mode =
                when (scheme) {
                    "http" -> ProxyMode.Http
                    "socks5", "socks5h" -> ProxyMode.Socks5
                    else -> return null
                }
            s = s.substring(schemeIdx + 3)
        }
        val cut = s.indexOfFirst { it == '/' || it == '?' || it == '#' }
        if (cut >= 0) s = s.substring(0, cut)
        if (s.isEmpty()) return null

        var user = ""
        var pass = ""
        val at = s.lastIndexOf('@')
        if (at >= 0) {
            val creds = s.substring(0, at)
            s = s.substring(at + 1)
            val colon = creds.indexOf(':')
            val rawUser = if (colon >= 0) creds.substring(0, colon) else creds
            val rawPass = if (colon >= 0) creds.substring(colon + 1) else ""
            user = percentDecode(rawUser) ?: return null
            pass = percentDecode(rawPass) ?: return null
            if (!validCred(user) || !validCred(pass)) return null
        }

        val host: String
        val portStr: String
        if (s.startsWith('[')) {
            val close = s.indexOf(']')
            if (close <= 1 || close + 1 >= s.length || s[close + 1] != ':') return null
            host = s.substring(1, close)
            portStr = s.substring(close + 2)
        } else {
            val colon = s.lastIndexOf(':')
            if (colon <= 0) return null
            host = s.substring(0, colon)
            portStr = s.substring(colon + 1)
        }

        val port = portStr.toIntOrNull() ?: return null
        if (!validHost(host) || port !in 1..MAX_PORT) return null
        return ProxyConfig(
            mode = mode,
            host = host,
            port = port,
            username = user,
            password = pass,
            hasPassword = pass.isNotEmpty(),
        )
    }

    private fun percentDecode(input: String): String? {
        val out = StringBuilder(input.length)
        val bytes = mutableListOf<Byte>()
        var i = 0
        while (i < input.length) {
            val ch = input[i]
            if (ch == '%') {
                if (i + 2 >= input.length) return null
                val hi = input[i + 1].digitToIntOrNull(16) ?: return null
                val lo = input[i + 2].digitToIntOrNull(16) ?: return null
                val b = ((hi shl 4) or lo).toByte()
                if (b == 0.toByte() || b == '\r'.code.toByte() || b == '\n'.code.toByte()) return null
                bytes.add(b)
                i += 3
            } else {
                if (bytes.isNotEmpty()) {
                    out.append(bytes.toByteArray().decodeToString(throwOnInvalidSequence = true))
                    bytes.clear()
                }
                if (ch == '\u0000' || ch == '\r' || ch == '\n') return null
                out.append(ch)
                i += 1
            }
        }
        if (bytes.isNotEmpty()) {
            out.append(bytes.toByteArray().decodeToString(throwOnInvalidSequence = true))
        }
        return out.toString()
    }
}
