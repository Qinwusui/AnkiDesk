package io.github.ankidesk.database

import android.content.Context
import androidx.room3.Room
import kotlinx.coroutines.Dispatchers

/** Opens the database in the app's private storage. */
fun createAnkiDatabase(context: Context): AnkiDatabase {
    val appContext = context.applicationContext
    val path = appContext.getDatabasePath(DATABASE_FILE_NAME).absolutePath
    return buildAnkiDatabase(Room.databaseBuilder<AnkiDatabase>(context = appContext, name = path), Dispatchers.IO)
}
