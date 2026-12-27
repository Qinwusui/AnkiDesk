package io.github.ankidesk.ui.app

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import java.security.MessageDigest
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

private const val STORE = "AndroidKeyStore"
private const val ALIAS = "io.github.ankidesk.connect-passwords.v1"
private const val AES_GCM = "AES/GCM/NoPadding"
private const val TAG_BITS = 128
private const val IV_BYTES = 12

internal actual fun platformConnectionPasswordVault(): ConnectionPasswordVault? =
    AndroidConnectionPasswords(AndroidAppContext.requireContext())

private class AndroidConnectionPasswords(context: Context) : ConnectionPasswordVault {
    private val preferences = context.getSharedPreferences("ankidesk_connection_passwords", Context.MODE_PRIVATE)

    override fun read(scope: String): String? {
        val entry = preferences.getString(entryName(scope), null) ?: return null
        val blob = Base64.decode(entry, Base64.NO_WRAP)
        // Only a missing entry means “not configured”. Never replace an unreadable record with defaults.
        check(blob.size >= IV_BYTES + TAG_BITS / Byte.SIZE_BITS)
        return decrypt(scope, blob, checkNotNull(getKey(create = false)))
    }

    private fun decrypt(scope: String, blob: ByteArray, key: SecretKey): String {
        val cipher = Cipher.getInstance(AES_GCM)
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(TAG_BITS, blob, 0, IV_BYTES))
        cipher.updateAAD(scope.encodeToByteArray())
        val plain = cipher.doFinal(blob, IV_BYTES, blob.size - IV_BYTES)
        return try {
            plain.decodeToString(throwOnInvalidSequence = true)
        } finally {
            plain.fill(0)
        }
    }

    override fun write(scope: String, password: String?) {
        val name = entryName(scope)
        val update = preferences.edit()
        if (password == null) {
            update.remove(name)
        } else {
            val cipher = Cipher.getInstance(AES_GCM)
            cipher.init(Cipher.ENCRYPT_MODE, getKey(create = true))
            cipher.updateAAD(scope.encodeToByteArray())
            val plain = password.encodeToByteArray()
            val protected =
                try {
                    cipher.doFinal(plain)
                } finally {
                    plain.fill(0)
                }
            check(cipher.iv.size == IV_BYTES)
            update.putString(name, Base64.encodeToString(cipher.iv + protected, Base64.NO_WRAP))
        }
        check(update.commit())
    }

    @Synchronized
    private fun getKey(create: Boolean): SecretKey? {
        val keystore = KeyStore.getInstance(STORE).apply { load(null) }
        return (keystore.getKey(ALIAS, null) as? SecretKey) ?: if (create) {
            KeyGenerator
                .getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE)
                .apply {
                    init(
                        KeyGenParameterSpec
                            .Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                            .build(),
                    )
                }.generateKey()
        } else {
            null
        }
    }

    private fun entryName(scope: String): String =
        Base64.encodeToString(MessageDigest.getInstance("SHA-256").digest(scope.encodeToByteArray()), Base64.URL_SAFE or Base64.NO_WRAP)
}
