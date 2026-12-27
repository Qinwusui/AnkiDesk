package io.github.ankidesk.database

import androidx.room3.Room
import kotlinx.cinterop.ExperimentalForeignApi
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.IO
import platform.Foundation.NSApplicationSupportDirectory
import platform.Foundation.NSFileManager
import platform.Foundation.NSUserDomainMask

/** Opens the database in the app's Application Support directory. */
@OptIn(ExperimentalForeignApi::class)
fun createAnkiDatabase(): AnkiDatabase {
    val directory =
        NSFileManager.defaultManager.URLForDirectory(
            directory = NSApplicationSupportDirectory,
            inDomain = NSUserDomainMask,
            appropriateForURL = null,
            create = true,
            error = null,
        )
    val path = requireNotNull(directory?.path) { "The Application Support directory is unavailable" }
    return buildAnkiDatabase(Room.databaseBuilder<AnkiDatabase>(name = "$path/$DATABASE_FILE_NAME"), Dispatchers.IO)
}
