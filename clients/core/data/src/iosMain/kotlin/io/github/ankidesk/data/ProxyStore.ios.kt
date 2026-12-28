@file:OptIn(kotlinx.cinterop.ExperimentalForeignApi::class, kotlinx.cinterop.BetaInteropApi::class)

package io.github.ankidesk.data

import kotlinx.cinterop.addressOf
import kotlinx.cinterop.alloc
import kotlinx.cinterop.memScoped
import kotlinx.cinterop.ptr
import kotlinx.cinterop.usePinned
import kotlinx.cinterop.value
import platform.CoreFoundation.CFDataCreate
import platform.CoreFoundation.CFDictionaryCreateMutable
import platform.CoreFoundation.CFDictionarySetValue
import platform.CoreFoundation.CFMutableDictionaryRef
import platform.CoreFoundation.CFStringCreateWithCString
import platform.CoreFoundation.CFTypeRefVar
import platform.CoreFoundation.kCFBooleanTrue
import platform.CoreFoundation.kCFStringEncodingUTF8
import platform.CoreFoundation.kCFTypeDictionaryKeyCallBacks
import platform.CoreFoundation.kCFTypeDictionaryValueCallBacks
import platform.Foundation.CFBridgingRelease
import platform.Foundation.NSData
import platform.Foundation.NSUserDefaults
import platform.Security.SecItemAdd
import platform.Security.SecItemCopyMatching
import platform.Security.SecItemDelete
import platform.Security.SecItemUpdate
import platform.Security.errSecItemNotFound
import platform.Security.errSecSuccess
import platform.Security.kSecAttrAccessible
import platform.Security.kSecAttrAccessibleWhenUnlockedThisDeviceOnly
import platform.Security.kSecAttrAccount
import platform.Security.kSecAttrService
import platform.Security.kSecClass
import platform.Security.kSecClassGenericPassword
import platform.Security.kSecMatchLimit
import platform.Security.kSecMatchLimitOne
import platform.Security.kSecReturnData
import platform.Security.kSecValueData
import platform.posix.memcpy
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.ProxyUriParser

private const val KEY_MODE = "ankidesk-proxy-mode"
private const val KEY_HOST = "ankidesk-proxy-host"
private const val KEY_PORT = "ankidesk-proxy-port"
private const val KEY_USER = "ankidesk-proxy-user"
private const val KEY_HAS_PASS = "ankidesk-proxy-has-pass"
private const val KC_SERVICE = "io.github.ankidesk.proxy"
private const val KC_ACCOUNT = "password"

@OptIn(ExperimentalUnsignedTypes::class)
class IosProxyStore : ProxyStore {
    private val defaults = NSUserDefaults.standardUserDefaults

    override fun load(): ProxyConfig {
        val mode = ProxyMode.fromWire(defaults.stringForKey(KEY_MODE))
        if (!mode.isManual) return ProxyConfig(mode = mode)
        val host = defaults.stringForKey(KEY_HOST).orEmpty()
        val port = defaults.integerForKey(KEY_PORT).toInt()
        val user = defaults.stringForKey(KEY_USER).orEmpty()
        if (!ProxyUriParser.validHost(host) || port !in 1..65535 || !ProxyUriParser.validCred(user)) {
            return ProxyConfig()
        }
        val wantPass = defaults.boolForKey(KEY_HAS_PASS)
        val password = if (wantPass) readKeychain().orEmpty() else ""
        return ProxyConfig(mode, host, port, user, password, password.isNotEmpty())
    }

    override fun save(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyConfig {
        if (!draft.mode.isManual) {
            clearPassword()
            defaults.removeObjectForKey(KEY_HOST)
            defaults.removeObjectForKey(KEY_PORT)
            defaults.removeObjectForKey(KEY_USER)
            defaults.removeObjectForKey(KEY_HAS_PASS)
            if (draft.mode == ProxyMode.Direct) {
                defaults.removeObjectForKey(KEY_MODE)
            } else {
                defaults.setObject(draft.mode.wire, forKey = KEY_MODE)
            }
            return ProxyConfig(mode = draft.mode)
        }
        val host = draft.host.trim()
        require(ProxyUriParser.validHost(host) && draft.port in 1..65535 && ProxyUriParser.validCred(draft.username) && ProxyUriParser.validCred(draft.password))
        val finalPass =
            when {
                draft.password.isNotEmpty() -> {
                    writeKeychain(draft.password)
                    draft.password
                }

                keepSavedPassword -> readKeychain().orEmpty()
                else -> {
                    clearPassword()
                    ""
                }
            }
        val hasPass = finalPass.isNotEmpty()
        defaults.setObject(draft.mode.wire, forKey = KEY_MODE)
        defaults.setObject(host, forKey = KEY_HOST)
        defaults.setInteger(draft.port.toLong(), forKey = KEY_PORT)
        defaults.setObject(draft.username, forKey = KEY_USER)
        defaults.setBool(hasPass, forKey = KEY_HAS_PASS)
        return ProxyConfig(draft.mode, host, draft.port, draft.username, finalPass, hasPass)
    }

    override fun clearPassword() {
        withBaseQuery { query ->
            SecItemDelete(query)
        }
    }

    private fun readKeychain(): String? =
        memScoped {
            var decoded: String? = null
            withBaseQuery { query ->
                CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue)
                CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne)
                val result = alloc<CFTypeRefVar>()
                val status = SecItemCopyMatching(query, result.ptr)
                val data = if (status == errSecSuccess) CFBridgingRelease(result.value) as? NSData else null
                decoded = data?.let(::nsDataToUtf8)
            }
            decoded
        }

    private fun writeKeychain(value: String) {
        val bytes = value.encodeToByteArray()
        val cfData =
            bytes.asUByteArray().usePinned { pinned ->
                CFDataCreate(null, pinned.addressOf(0), bytes.size.toLong())
            } ?: return
        try {
            withBaseQuery { query ->
                val status = SecItemCopyMatching(query, null)
                if (status == errSecSuccess) {
                    val attrs =
                        CFDictionaryCreateMutable(
                            null,
                            0,
                            kCFTypeDictionaryKeyCallBacks.ptr,
                            kCFTypeDictionaryValueCallBacks.ptr,
                        )
                    try {
                        CFDictionarySetValue(attrs, kSecValueData, cfData)
                        CFDictionarySetValue(attrs, kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly)
                        SecItemUpdate(query, attrs)
                    } finally {
                        CFBridgingRelease(attrs)
                    }
                } else if (status == errSecItemNotFound) {
                    CFDictionarySetValue(query, kSecValueData, cfData)
                    CFDictionarySetValue(query, kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly)
                    SecItemAdd(query, null)
                }
            }
        } finally {
            CFBridgingRelease(cfData)
        }
    }

    private inline fun withBaseQuery(block: (CFMutableDictionaryRef?) -> Unit) {
        val serviceRef = CFStringCreateWithCString(null, KC_SERVICE, kCFStringEncodingUTF8)
        val accountRef = CFStringCreateWithCString(null, KC_ACCOUNT, kCFStringEncodingUTF8)
        val query =
            CFDictionaryCreateMutable(
                null,
                0,
                kCFTypeDictionaryKeyCallBacks.ptr,
                kCFTypeDictionaryValueCallBacks.ptr,
            )
        try {
            CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword)
            CFDictionarySetValue(query, kSecAttrService, serviceRef)
            CFDictionarySetValue(query, kSecAttrAccount, accountRef)
            block(query)
        } finally {
            CFBridgingRelease(query)
            CFBridgingRelease(accountRef)
            CFBridgingRelease(serviceRef)
        }
    }
}

private fun nsDataToUtf8(data: NSData): String {
    val length = data.length.toInt()
    if (length <= 0) return ""
    val bytes = ByteArray(length)
    bytes.usePinned { pinned ->
        memcpy(pinned.addressOf(0), data.bytes, data.length)
    }
    return bytes.decodeToString()
}
