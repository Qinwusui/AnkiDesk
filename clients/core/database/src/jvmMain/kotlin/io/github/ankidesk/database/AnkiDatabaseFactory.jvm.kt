package io.github.ankidesk.database

import androidx.room3.Room
import kotlinx.coroutines.Dispatchers
import java.io.File

/** Opens the database stored in [databaseFile], creating the file and its directory if needed. */
fun createAnkiDatabase(databaseFile: File): AnkiDatabase {
    databaseFile.absoluteFile.parentFile?.mkdirs()
    return buildAnkiDatabase(Room.databaseBuilder<AnkiDatabase>(name = databaseFile.absolutePath), Dispatchers.IO)
}
