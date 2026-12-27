package io.github.ankidesk.ui.app

import kotlinx.coroutines.runBlocking
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class ExchangeDestinationTest {
    @Test
    fun unsafeNamesAreRejected() {
        listOf("", "..", "../image.png", "C:notes.txt", "a\\b", "a\u0000b", "name.", "name ").forEach {
            assertFalse(validComponent(it))
        }
        assertTrue(validComponent("远端 notes.txt"))
    }

    @Test fun preservesExistingDestinationAndPublishesTheVerifiedCopy() =
        runBlocking {
            val directory = Files.createTempDirectory("ankidesk-exchange-test").toFile().canonicalFile
            try {
                val original = directory.resolve("sample.bin").apply { writeBytes(byteArrayOf(1, 2, 3)) }
                val staging = directory.resolve(".sample.partial").apply { writeBytes(byteArrayOf(4, 5, 6)) }
                val result = FileTestStorage.publish(directory.path, directory.path, original.name, staging, hashFile(staging))
                assertContentEquals(byteArrayOf(1, 2, 3), original.readBytes())
                assertEquals(directory.resolve("sample (1).bin").path, result)
                assertContentEquals(byteArrayOf(4, 5, 6), java.io.File(result).readBytes())
                assertFalse(staging.exists())
            } finally {
                directory.deleteRecursively()
            }
        }
}
