package io.github.ankidesk.ui.app

import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import java.util.UUID
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class ClientPreferencesTest {
    @Test fun nicknamesSurviveRestartAndAreScopedToAccountAndDevice() {
        AndroidAppContext.init(RuntimeEnvironment.getApplication())
        val user = UUID.randomUUID().toString()
        val device = UUID.randomUUID().toString()
        val server = "https://example.invalid"
        createPlatformClientPreferences().setDeviceRemark(server, user, device, "书房 Mac")
        val restarted = createPlatformClientPreferences()
        assertEquals("书房 Mac", restarted.deviceRemark("$server/", user, device))
        assertNull(restarted.deviceRemark(server, "another", device))
        assertNull(restarted.deviceRemark(server, user, "another"))
        assertNull(restarted.deviceRemark("https://other.invalid", user, device))
        restarted.setDeviceRemark(server, user, device, null)
        assertNull(createPlatformClientPreferences().deviceRemark(server, user, device))
    }

    @Test fun independentPreferencesSurviveRestartAndPreserveOtherChoices() {
        AndroidAppContext.init(RuntimeEnvironment.getApplication())
        val first = createPlatformClientPreferences()
        assertNull(first.trackpad)
        assertEquals(true, first.autoClipboard)
        assertEquals("smart", first.qualityPreset)
        assertEquals("auto_landscape", first.orientationLock)
        assertEquals("fit", first.displayScaleMode)
        assertNull(first.customDownloadUri)
        first.autoClipboard = false
        first.qualityPreset = "smooth"
        first.orientationLock = "portrait"
        first.displayScaleMode = "fill"
        first.customDownloadUri = "content://downloads/tree"
        first.language = "zh"
        first.theme = "dark"
        first.trackpad = true
        first.trackpadSensitivity = 150
        val restarted = createPlatformClientPreferences()
        assertEquals(false, restarted.autoClipboard)
        assertEquals("smooth", restarted.qualityPreset)
        assertEquals("portrait", restarted.orientationLock)
        assertEquals("fill", restarted.displayScaleMode)
        assertEquals("content://downloads/tree", restarted.customDownloadUri)
        assertEquals(true, restarted.trackpad)
        assertEquals(150, restarted.trackpadSensitivity)
        assertEquals("zh", restarted.language)
        assertEquals("dark", restarted.theme)
        restarted.trackpad = false
        assertEquals(false, createPlatformClientPreferences().trackpad)
        AndroidAppContext.requireContext().getSharedPreferences("ankidesk_client_ui", 0)
            .edit().putString("input-mode", "corrupt").apply()
        assertNull(createPlatformClientPreferences().trackpad)
    }
}
