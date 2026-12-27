package io.github.ankidesk.database

import androidx.room3.Room
import androidx.sqlite.driver.AndroidSQLiteDriver
import kotlinx.coroutines.Dispatchers
import org.robolectric.RuntimeEnvironment
import java.io.File

/** Exercise Room against Android SQLite, not a desktop build of the bundled JNI driver. */
internal fun createTestDatabase(file: File? = null): AnkiDatabase {
    val context = RuntimeEnvironment.getApplication()
    file?.absoluteFile?.parentFile?.mkdirs()
    val builder = if (file == null) {
        Room.inMemoryDatabaseBuilder<AnkiDatabase>(context)
    } else {
        Room.databaseBuilder<AnkiDatabase>(context, file.absolutePath)
    }
    return builder.setDriver(AndroidSQLiteDriver()).setQueryCoroutineContext(Dispatchers.IO).build()
}
