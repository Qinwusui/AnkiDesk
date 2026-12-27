package io.github.ankidesk.ui.app

import org.junit.Assume.assumeTrue

internal fun requireLiveVariable(name: String, environment: Map<String, String> = System.getenv()): String =
    requireNotNull(environment[name]?.trim()?.takeIf { it.isNotEmpty() }) {
        "Live E2E was explicitly enabled but required environment variable $name is missing or blank"
    }

internal fun liveServerUrl(): String {
    val configuredUrl = System.getenv("ANKIDESK_E2E_SERVER_URL")
    val enabled = System.getenv("ANKIDESK_LIVE_M1_E2E") == "1" || configuredUrl != null
    assumeTrue("Live auth/device E2E is opt-in; configure ANKIDESK_E2E_SERVER_URL", enabled)
    return requireLiveVariable("ANKIDESK_E2E_SERVER_URL").trimEnd('/')
}
