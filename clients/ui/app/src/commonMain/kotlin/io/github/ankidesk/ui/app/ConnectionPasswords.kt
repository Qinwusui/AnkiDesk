package io.github.ankidesk.ui.app

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.feature.devices.DeviceConnectionTarget
import io.github.ankidesk.feature.devices.DeviceConnections

/** Passwords are kept out of the app's ordinary preferences and observable UI state. */
internal interface ConnectionPasswordVault {
    fun read(scope: String): String?

    /** Called only by the explicit restore action in Settings. */
    fun readWithConsent(scope: String): String? = read(scope)

    fun write(scope: String, password: String?)
}

internal expect fun platformConnectionPasswordVault(): ConnectionPasswordVault?

internal fun connectionPasswordScope(server: String, accountId: String, deviceId: String): String =
    listOf(server.trimEnd('/'), accountId, deviceId).joinToString("") { "${it.length}:$it" }

internal class AppDeviceConnections(
    private val server: String,
    private val accountId: String,
    private val vault: ConnectionPasswordVault?,
    private val stillAuthorized: () -> Boolean,
    private val start:
        suspend (DeviceConnectionTarget, String, Boolean, ConnectionPasswordKind, Boolean, (ConnectionPasswordResult, String) -> Unit) -> Boolean,
    private val startByCode:
        suspend (String, String, Boolean, (ConnectionPasswordResult, String) -> Unit) -> Boolean = { _, _, _, _ -> false },
) : DeviceConnections {
    constructor(
        server: String,
        accountId: String,
        vault: ConnectionPasswordVault?,
        stillAuthorized: () -> Boolean,
        start:
            suspend (DeviceConnectionTarget, String, Boolean, ConnectionPasswordKind, (ConnectionPasswordResult, String) -> Unit) -> Boolean,
    ) : this(
        server = server,
        accountId = accountId,
        vault = vault,
        stillAuthorized = stillAuthorized,
        start = { target, password, forceRelay, kind, _, onResult ->
            start(target, password, forceRelay, kind, onResult)
        },
    )

    override val canRememberPassword: Boolean get() = vault != null

    override suspend fun hasPassword(deviceId: String): Boolean = load(deviceId) != null

    override suspend fun forgetPassword(deviceId: String) {
        withContext(Dispatchers.Default) { if (stillAuthorized()) write(scope(deviceId), null) }
    }

    override suspend fun connect(
        target: DeviceConnectionTarget,
        password: String,
        remember: Boolean,
        forceRelay: Boolean,
        kind: ConnectionPasswordKind,
    ): Boolean {
        val permanent = kind == ConnectionPasswordKind.Permanent
        val saved = if (stillAuthorized() && permanent && password.isBlank()) load(target.id) else null
        val resolved = saved ?: password
        if (!stillAuthorized() || (!permanent && resolved.isBlank())) return false
        val key = scope(target.id)
        return start(target, resolved, forceRelay, kind, saved != null) { result, tested ->
            if (permanent && stillAuthorized()) storeResult(key, saved, remember, result, tested)
        }
    }

    override suspend fun connectByCode(
        connectCode: String,
        password: String,
        remember: Boolean,
        knownPeerDeviceId: String,
    ): Boolean {
        val codeKey = "code:" + scope(connectCode)
        val saved =
            if (stillAuthorized() && password.isBlank()) {
                knownPeerDeviceId.takeIf(String::isNotBlank)?.let { load(it) }
                    ?: withContext(Dispatchers.Default) { runCatching { vault?.read(codeKey) }.getOrNull() }
            } else {
                null
            }
        val resolved = saved ?: password
        if (!stillAuthorized()) return false
        return startByCode(connectCode, resolved, saved != null) { result, tested ->
            if (stillAuthorized()) {
                storeResult(codeKey, saved, remember, result, tested)
                if (knownPeerDeviceId.isNotBlank()) storeResult(scope(knownPeerDeviceId), saved, remember, result, tested)
            }
        }
    }

    private fun storeResult(key: String, saved: String?, remember: Boolean, result: ConnectionPasswordResult, tested: String) {
        when (result) {
            ConnectionPasswordResult.Accepted -> {
                val newValue = tested.takeIf { remember && it.isNotBlank() }
                if (newValue != saved || (tested.isNotBlank() && !remember)) write(key, newValue)
            }

            ConnectionPasswordResult.Rejected -> {
                write(key, null)
            }
        }
    }

    private suspend fun load(deviceId: String): String? =
        withContext(Dispatchers.Default) {
            if (stillAuthorized()) runCatching { vault?.read(scope(deviceId)) }.getOrNull() else null
        }

    private fun write(key: String, password: String?) {
        runCatching { vault?.write(key, password) }
    }

    private fun scope(deviceId: String): String = connectionPasswordScope(server, accountId, deviceId)
}
