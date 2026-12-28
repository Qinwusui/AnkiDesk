package io.github.ankidesk.data

import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode

interface ProxyStore {
    fun load(): ProxyConfig

    /**
     * Persists the configuration. Implementations MUST immediately delete any stored
     * password when [draft].mode is [ProxyMode.Direct] or [ProxyMode.System], or when
     * [draft].password is empty and [keepSavedPassword] is false.
     */
    fun save(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyConfig

    fun clearPassword()
}

class InMemoryProxyStore(initial: ProxyConfig = ProxyConfig()) : ProxyStore {
    private var current = initial

    override fun load(): ProxyConfig = current

    override fun save(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyConfig {
        if (!draft.mode.isManual) {
            current = ProxyConfig(mode = draft.mode)
            return current
        }
        val finalPass =
            when {
                draft.password.isNotEmpty() -> draft.password
                keepSavedPassword -> current.password
                else -> ""
            }
        current =
            draft.copy(
                host = draft.host.trim(),
                password = finalPass,
                hasPassword = finalPass.isNotEmpty(),
            )
        return current
    }

    override fun clearPassword() {
        current = current.copy(password = "", hasPassword = false)
    }
}
