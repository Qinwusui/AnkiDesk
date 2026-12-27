package io.github.ankidesk.ui.app

internal actual fun platformConnectionPasswordVault(): ConnectionPasswordVault? = object : ConnectionPasswordVault {
    override fun read(scope: String) = iosMedia.readSecret(scope)
    override fun write(scope: String, password: String?) = iosMedia.saveSecret(scope, password)
}
