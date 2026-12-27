package io.github.ankidesk.database

import androidx.room3.ConstructedBy
import androidx.room3.Database
import androidx.room3.RoomDatabase
import androidx.room3.RoomDatabaseConstructor
import androidx.sqlite.driver.bundled.BundledSQLiteDriver
import kotlin.coroutines.CoroutineContext

internal const val DATABASE_FILE_NAME = "ankidesk.db"

/** The local database. It caches server data so the app has something to show while offline. */
@Database(entities = [DeviceEntity::class], version = 2)
@ConstructedBy(AnkiDatabaseConstructor::class)
abstract class AnkiDatabase : RoomDatabase() {
    abstract fun deviceDao(): DeviceDao
}

// The Room compiler generates the actual implementation for every target.
@Suppress("KotlinNoActualForExpect")
expect object AnkiDatabaseConstructor : RoomDatabaseConstructor<AnkiDatabase> {
    override fun initialize(): AnkiDatabase
}

/** Finishes a platform-specific builder with the SQLite driver bundled with the app. */
internal fun buildAnkiDatabase(builder: RoomDatabase.Builder<AnkiDatabase>, queryContext: CoroutineContext): AnkiDatabase =
    builder
        .setDriver(BundledSQLiteDriver())
        .fallbackToDestructiveMigration(dropAllTables = true)
        .setQueryCoroutineContext(queryContext)
        .build()
