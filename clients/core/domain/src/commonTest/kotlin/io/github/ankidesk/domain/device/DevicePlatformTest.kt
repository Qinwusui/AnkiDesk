package io.github.ankidesk.domain.device

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class DevicePlatformTest {
    @Test
    fun wireNamesAreTheOnesTheServerAccepts() {
        assertEquals(listOf("macos", "windows", "linux", "android", "ios"), DevicePlatform.entries.map { it.wireName })
    }

    @Test
    fun everyWireNameMapsBackToItsPlatform() {
        for (platform in DevicePlatform.entries) {
            assertEquals(platform, DevicePlatform.fromWireName(platform.wireName))
        }
    }

    @Test
    fun unknownWireNameGivesNull() {
        assertNull(DevicePlatform.fromWireName("plan9"))
        assertNull(DevicePlatform.fromWireName("MacOS"))
    }

    @Test
    fun onlyIosCannotBeControlled() {
        assertEquals(listOf(DevicePlatform.Ios), DevicePlatform.entries.filterNot { it.canBeControlled })
    }
}
