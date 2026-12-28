package io.github.ankidesk.data

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.ProxyUriParser
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

private const val PROXY_PREFS = "ankidesk_proxy_prefs"
private const val PROXY_SECRET_PREFS = "ankidesk_proxy_secret"
private const val KEY_MODE = "mode"
private const val KEY_HOST = "host"
private const val KEY_PORT = "port"
private const val KEY_USER = "username"
private const val KEY_HAS_PASS = "has_password"
private const val KEY_PASS_BLOB = "password_blob"

private const val KEYSTORE_NAME = "AndroidKeyStore"
private const val KEY_ALIAS = "io.github.ankidesk.proxy-password.v1"
private const val AES_GCM = "AES/GCM/NoPadding"
private const val TAG_BITS = 128
private const val IV_BYTES = 12
private val AAD = "ankidesk-proxy-v1".encodeToByteArray()

class AndroidProxyStore(context: Context) : ProxyStore {
    private val prefs = context.applicationContext.getSharedPreferences(PROXY_PREFS, Context.MODE_PRIVATE)
    private val secretPrefs = context.applicationContext.getSharedPreferences(PROXY_SECRET_PREFS, Context.MODE_PRIVATE)

    override fun load(): ProxyConfig {
        val mode = ProxyMode.fromWire(prefs.getString(KEY_MODE, ProxyMode.Direct.wire))
        if (!mode.isManual) return ProxyConfig(mode = mode)
        val host = prefs.getString(KEY_HOST, "").orEmpty()
        val port = prefs.getInt(KEY_PORT, 0)
        val username = prefs.getString(KEY_USER, "").orEmpty()
        if (!ProxyUriParser.validHost(host) || port !in 1..65535 || !ProxyUriParser.validCred(username)) {
            return ProxyConfig()
        }
        val wantPass = prefs.getBoolean(KEY_HAS_PASS, false)
        val password = if (wantPass) runCatching { readSecret() }.getOrNull().orEmpty() else ""
        return ProxyConfig(
            mode = mode,
            host = host,
            port = port,
            username = username,
            password = password,
            hasPassword = password.isNotEmpty(),
        )
    }

    override fun save(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyConfig {
        if (!draft.mode.isManual) {
            clearPassword()
            if (draft.mode == ProxyMode.Direct) {
                prefs.edit().clear().commit()
            } else {
                prefs
                    .edit()
                    .clear()
                    .putString(KEY_MODE, draft.mode.wire)
                    .commit()
            }
            return ProxyConfig(mode = draft.mode)
        }
        val host = draft.host.trim()
        require(ProxyUriParser.validHost(host) && draft.port in 1..65535 && ProxyUriParser.validCred(draft.username) && ProxyUriParser.validCred(draft.password)) {
            "Invalid proxy configuration"
        }
        val finalPass =
            when {
                draft.password.isNotEmpty() -> {
                    writeSecret(draft.password)
                    draft.password
                }

                keepSavedPassword -> runCatching { readSecret() }.getOrNull().orEmpty()
                else -> {
                    clearPassword()
                    ""
                }
            }
        val hasPass = finalPass.isNotEmpty()
        prefs
            .edit()
            .putString(KEY_MODE, draft.mode.wire)
            .putString(KEY_HOST, host)
            .putInt(KEY_PORT, draft.port)
            .putString(KEY_USER, draft.username)
            .putBoolean(KEY_HAS_PASS, hasPass)
            .commit()
        return ProxyConfig(draft.mode, host, draft.port, draft.username, finalPass, hasPass)
    }

    override fun clearPassword() {
        secretPrefs.edit().remove(KEY_PASS_BLOB).commit()
    }

    private fun readSecret(): String? {
        val raw = secretPrefs.getString(KEY_PASS_BLOB, null) ?: return null
        val blob = Base64.decode(raw, Base64.NO_WRAP)
        if (blob.size < IV_BYTES + TAG_BITS / Byte.SIZE_BITS) return null
        val key = getKey(create = false) ?: return null
        val cipher = Cipher.getInstance(AES_GCM)
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(TAG_BITS, blob, 0, IV_BYTES))
        cipher.updateAAD(AAD)
        val plain = cipher.doFinal(blob, IV_BYTES, blob.size - IV_BYTES)
        return try {
            plain.decodeToString(throwOnInvalidSequence = true)
        } finally {
            plain.fill(0)
        }
    }

    private fun writeSecret(password: String) {
        val cipher = Cipher.getInstance(AES_GCM)
        cipher.init(Cipher.ENCRYPT_MODE, getKey(create = true)!!)
        cipher.updateAAD(AAD)
        val plain = password.encodeToByteArray()
        val encrypted =
            try {
                cipher.doFinal(plain)
            } finally {
                plain.fill(0)
            }
        check(cipher.iv.size == IV_BYTES)
        secretPrefs.edit().putString(KEY_PASS_BLOB, Base64.encodeToString(cipher.iv + encrypted, Base64.NO_WRAP)).commit()
    }

    @Synchronized
    private fun getKey(create: Boolean): SecretKey? {
        val ks = KeyStore.getInstance(KEYSTORE_NAME).apply { load(null) }
        return (ks.getKey(KEY_ALIAS, null) as? SecretKey) ?: if (create) {
            KeyGenerator
                .getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE_NAME)
                .apply {
                    init(
                        KeyGenParameterSpec
                            .Builder(KEY_ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                            .build(),
                    )
                }.generateKey()
        } else {
            null
        }
    }
}
