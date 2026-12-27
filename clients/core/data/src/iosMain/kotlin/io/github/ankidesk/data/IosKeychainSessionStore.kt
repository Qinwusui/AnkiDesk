package io.github.ankidesk.data

import kotlinx.cinterop.ExperimentalForeignApi
import kotlinx.cinterop.addressOf
import kotlinx.cinterop.alloc
import kotlinx.cinterop.memScoped
import kotlinx.cinterop.ptr
import kotlinx.cinterop.usePinned
import kotlinx.cinterop.value
import kotlinx.serialization.json.Json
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
import platform.Security.SecItemAdd
import platform.Security.SecItemCopyMatching
import platform.Security.SecItemUpdate
import platform.Security.errSecItemNotFound
import platform.Security.errSecSuccess
import platform.Security.kSecAttrAccount
import platform.Security.kSecAttrService
import platform.Security.kSecClass
import platform.Security.kSecClassGenericPassword
import platform.Security.kSecMatchLimit
import platform.Security.kSecMatchLimitOne
import platform.Security.kSecReturnData
import platform.Security.kSecValueData
import platform.posix.memcpy

private const val KEYCHAIN_SERVICE = "io.github.ankidesk.session"
private const val KEYCHAIN_ACCOUNT = "default"

private val IOS_SESSION_JSON =
    Json {
        ignoreUnknownKeys = true
        encodeDefaults = true
    }

@OptIn(ExperimentalForeignApi::class, ExperimentalUnsignedTypes::class)
class IosKeychainSessionStore : SessionStore {
    override fun load(): PersistedSession {
        val raw = readKeychainText()
        return if (raw == null) {
            PersistedSession()
        } else {
            runCatching { IOS_SESSION_JSON.decodeFromString<PersistedSession>(raw) }.getOrDefault(PersistedSession())
        }
    }

    override fun save(session: PersistedSession) {
        val bytes = IOS_SESSION_JSON.encodeToString(session).encodeToByteArray()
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
                        SecItemUpdate(query, attrs)
                    } finally {
                        CFBridgingRelease(attrs)
                    }
                } else if (status == errSecItemNotFound) {
                    CFDictionarySetValue(query, kSecValueData, cfData)
                    SecItemAdd(query, null)
                }
            }
        } finally {
            CFBridgingRelease(cfData)
        }
    }

    private fun readKeychainText(): String? =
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

    private inline fun withBaseQuery(block: (CFMutableDictionaryRef?) -> Unit) {
        val serviceRef = CFStringCreateWithCString(null, KEYCHAIN_SERVICE, kCFStringEncodingUTF8)
        val accountRef = CFStringCreateWithCString(null, KEYCHAIN_ACCOUNT, kCFStringEncodingUTF8)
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

@OptIn(ExperimentalForeignApi::class)
private fun nsDataToUtf8(data: NSData): String {
    val length = data.length.toInt()
    if (length <= 0) return ""
    val bytes = ByteArray(length)
    bytes.usePinned { pinned ->
        memcpy(pinned.addressOf(0), data.bytes, data.length)
    }
    return bytes.decodeToString()
}
