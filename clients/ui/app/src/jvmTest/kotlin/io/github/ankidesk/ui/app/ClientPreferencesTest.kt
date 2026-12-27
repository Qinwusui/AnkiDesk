package io.github.ankidesk.ui.app

import java.util.UUID
import java.util.prefs.Preferences
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class ClientPreferencesTest {
    @Test fun nicknamesSurviveRestartAndAreScopedToAccountAndDevice() {
        val node = Preferences.userRoot().node("ankidesk-tests/${UUID.randomUUID()}")
        try {
            val user = UUID.randomUUID().toString()
            val device = UUID.randomUUID().toString()
            val server = "https://example.invalid"
            JvmClientPreferences(node).setDeviceRemark(server, user, device, "书房 Mac")
            val restarted = JvmClientPreferences(node)
            assertEquals("书房 Mac", restarted.deviceRemark("$server/", user, device))
            assertNull(restarted.deviceRemark(server, "another", device))
            assertNull(restarted.deviceRemark(server, user, "another"))
            assertNull(restarted.deviceRemark("https://other.invalid", user, device))
            restarted.setDeviceRemark(server, user, device, null)
            assertNull(JvmClientPreferences(node).deviceRemark(server, user, device))
        } finally {
            node.removeNode()
        }
    }

    @Test fun independentPreferencesSurviveRestartAndPreserveOtherChoices() {
        val node = Preferences.userRoot().node("ankidesk-tests/${UUID.randomUUID()}")
        try {
            val first = JvmClientPreferences(node)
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
            val restarted = JvmClientPreferences(node)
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
            assertEquals(false, JvmClientPreferences(node).trackpad)
            node.put("input-mode", "corrupt")
            assertNull(JvmClientPreferences(node).trackpad)
        } finally {
            node.removeNode()
        }
    }
}
