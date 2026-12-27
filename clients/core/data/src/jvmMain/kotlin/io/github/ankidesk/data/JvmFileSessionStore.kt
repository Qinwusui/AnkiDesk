package io.github.ankidesk.data

import kotlinx.serialization.json.Json
import java.io.File
import java.nio.file.Files
import java.nio.file.attribute.PosixFilePermission

private val SESSION_JSON =
    Json {
        ignoreUnknownKeys = true
        encodeDefaults = true
    }

/** Stores the session JSON in a user-only file (`0600` on POSIX filesystems). */
class JvmFileSessionStore(private val file: File = defaultSessionFile()) : SessionStore {
    override fun load(): PersistedSession {
        if (!file.exists()) return PersistedSession()
        return runCatching {
            SESSION_JSON.decodeFromString<PersistedSession>(file.readText())
        }.getOrDefault(PersistedSession())
    }

    override fun save(session: PersistedSession) {
        file.absoluteFile.parentFile?.mkdirs()
        file.writeText(SESSION_JSON.encodeToString(session))
        runCatching {
            Files.setPosixFilePermissions(
                file.toPath(),
                setOf(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE),
            )
        }
    }

    companion object {
        fun defaultSessionFile(): File = File(System.getProperty("user.home"), ".ankidesk/client-session.json")
    }
}
