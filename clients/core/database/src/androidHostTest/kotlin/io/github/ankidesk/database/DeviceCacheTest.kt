package io.github.ankidesk.database

import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.time.Instant

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class DeviceCacheTest {
    private val database = createTestDatabase()
    private val cache = DeviceCache(database)
    private val fetchedAt = Instant.fromEpochMilliseconds(1_700_000_000_000)

    private fun device(id: String, name: String = id) = Device(id, name, DevicePlatform.Linux, online = false, lastSeenAt = null)

    @AfterTest
    fun closeDatabase() {
        database.close()
    }

    @Test
    fun startsEmpty() =
        runTest {
            assertEquals(emptyList(), cache.observe().first())
        }

    @Test
    fun returnsWhatWasStored() =
        runTest {
            val mac =
                Device(
                    id = "0192f0c2-0000-7000-8000-000000000001",
                    name = "Mac mini",
                    platform = DevicePlatform.MacOs,
                    online = true,
                    lastSeenAt = Instant.fromEpochMilliseconds(1_699_999_999_123),
                )
            val phone = Device("0192f0c2-0000-7000-8000-000000000002", "iPhone", DevicePlatform.Ios, online = false, lastSeenAt = null)
            cache.replaceAll(listOf(mac, phone), fetchedAt)
            assertEquals(listOf(mac, phone), cache.observe().first().sortedBy { it.id })
        }

    @Test
    fun devicesAreOrderedByName() =
        runTest {
            cache.replaceAll(listOf(device("1", "zeta"), device("2", "alpha"), device("3", "mid")), fetchedAt)
            assertEquals(listOf("alpha", "mid", "zeta"), cache.observe().first().map { it.name })
        }

    @Test
    fun replaceAllUpdatesKeptDevicesAndDropsTheRest() =
        runTest {
            cache.replaceAll(listOf(device("a"), device("b")), fetchedAt)
            cache.replaceAll(listOf(device("b", "renamed"), device("c")), fetchedAt)
            assertEquals(listOf("c" to "c", "b" to "renamed"), cache.observe().first().map { it.id to it.name })
        }

    @Test
    fun replaceAllWithNothingEmptiesTheCache() =
        runTest {
            cache.replaceAll(listOf(device("a")), fetchedAt)
            cache.replaceAll(emptyList(), fetchedAt)
            assertEquals(emptyList(), cache.observe().first())
        }

    @Test
    fun observeEmitsAgainAfterAChange() =
        runTest {
            val emissions = Channel<List<Device>>(Channel.UNLIMITED)
            backgroundScope.launch { cache.observe().collect { emissions.send(it) } }
            // The first emission proves the collector is subscribed before the change is made.
            assertEquals(emptyList(), emissions.receive())
            cache.replaceAll(listOf(device("a")), fetchedAt)
            assertEquals(listOf("a"), emissions.receive().map { it.id })
        }

    @Test
    fun rowsWithAnUnknownPlatformAreSkipped() =
        runTest {
            val unknown = DeviceEntity("x", "future device", "plan9", online = true, lastSeenAtEpochMs = null, cachedAtEpochMs = 0)
            database.deviceDao().upsertAll(listOf(unknown, device("a").toEntity(fetchedAt)))
            assertEquals(listOf("a"), cache.observe().first().map { it.id })
        }

    @Test
    fun clearRemovesEverything() =
        runTest {
            cache.replaceAll(listOf(device("a"), device("b")), fetchedAt)
            cache.clear()
            assertEquals(emptyList(), cache.observe().first())
        }

    @Test
    fun dataSurvivesReopeningTheFile() =
        runTest {
            val directory = File(System.getProperty("java.io.tmpdir"), "ankidesk-db-test-${System.nanoTime()}")
            val file = File(directory, "nested/ankidesk.db")
            try {
                val first = createTestDatabase(file)
                DeviceCache(first).replaceAll(listOf(device("a")), fetchedAt)
                first.close()

                val second = createTestDatabase(file)
                assertEquals(listOf("a"), DeviceCache(second).observe().first().map { it.id })
                second.close()
            } finally {
                directory.deleteRecursively()
            }
        }
}
