package io.github.ankidesk.feature.devices

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextClearance
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.v2.runComposeUiTest
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w400dp-h760dp-mdpi")
class DeviceDetailsUiTest {
    @Test
    fun sameNameMacsShowTheCodeSuffixInBothLayoutsAndKeepTheOriginalTarget() =
        runComposeUiTest {
            val a = Device("id-a001", "AnkiDesk", DevicePlatform.MacOs, true, null, "123 450 042")
            val b = a.copy(id = "id-b002", connectCode = "234567891", online = false)
            val state = mutableStateOf(DevicesUiState(AccountUser("u", "demo@example.com", true, "zh"), "self", listOf(a, b)))
            val strings = devicesStrings(true)
            var selected = ""
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    DeviceCollectionPane(state.value, strings, { selected = it }, {}, Modifier.fillMaxSize())
                }
            }
            onNodeWithText("0042").assertIsDisplayed().performClick()
            runOnIdle {
                assertEquals(a.id, selected)
                state.value = state.value.copy(viewMode = DevicesViewMode.Cards)
            }
            onNodeWithText("7891").assertIsDisplayed().performClick()
            runOnIdle {
                assertEquals(b.id, selected)
                state.value = state.value.copy(devices = listOf(a.copy(connectCode = "invalid"), b))
            }
            onNodeWithText("0042").assertDoesNotExist()
            onNodeWithText("a001").assertIsDisplayed()
            assertEquals("0042", deviceSuffix(a))
        }

    @Config(qualifiers = "w390dp-h760dp-mdpi")
    @Test
    fun pencilEditsOnlyThatDeviceWithoutSelectingOrConnecting() =
        runComposeUiTest {
            val a = Device("id-a001", "AnkiDesk", DevicePlatform.MacOs, true, null, "123450042")
            val b = a.copy(id = "id-b002", connectCode = "234567891", online = false)
            val state = mutableStateOf(DevicesUiState(AccountUser("u", "demo@example.com", true, "en"), a.id, listOf(a, b)))
            val intents = mutableListOf<DevicesIntent>()
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    DeviceDiscovery(
                        state.value,
                        devicesStrings(false),
                        { intents += it },
                        null,
                        { error("No navigation expected") },
                        Modifier.fillMaxSize(),
                    )
                }
            }
            onNodeWithContentDescription("Edit nickname: AnkiDesk 0042").performClick()
            onNodeWithContentDescription("Device nickname").performTextInput("not saved")
            onNodeWithText("Cancel").performClick()
            runOnIdle {
                assertEquals(emptyList(), intents)
                state.value = state.value.copy(viewMode = DevicesViewMode.Cards)
            }
            onNodeWithContentDescription("Edit nickname: AnkiDesk 7891").performClick()
            onNodeWithContentDescription("Device nickname").performTextInput("  Desk Mac  ")
            onNodeWithText("Save").performClick()
            runOnIdle {
                assertEquals(DevicesIntent.SetDeviceRemark(b.id, "Desk Mac"), intents.single())
                state.value = state.value.copy(remarks = mapOf(b.id to "Desk Mac"))
            }
            onNodeWithText("Desk Mac").assertIsDisplayed()
            onNodeWithText("AnkiDesk").assertIsDisplayed()
            onNodeWithContentDescription("Edit nickname: Desk Mac 7891").performClick()
            onNodeWithContentDescription("Device nickname")
                .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("Desk Mac")))
                .performTextClearance()
            onNodeWithText("Save").performClick()
            runOnIdle { assertEquals(DevicesIntent.SetDeviceRemark(b.id, ""), intents.last()) }
        }

    @Config(qualifiers = "w360dp-h680dp-mdpi")
    @Test
    fun quickConnectPencilNeverStartsASessionAndTheNameStillTargetsTheOriginalId() =
        runComposeUiTest {
            val device = Device("id-a001", "AnkiDesk", DevicePlatform.MacOs, true, null, "123450042")
            val state =
                DevicesUiState(
                    AccountUser("u", "demo@example.com", true, "en"),
                    "self",
                    listOf(device),
                    remarks =
                        mapOf(device.id to "Office Mac"),
                )
            val intents = mutableListOf<DevicesIntent>()
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    QuickConnectDevice(device, state, devicesStrings(false)) { intents += it }
                }
            }
            onNodeWithContentDescription("Edit nickname: Office Mac 0042").performClick()
            onNodeWithText("Cancel").performClick()
            runOnIdle { assertEquals(emptyList(), intents) }
            onNodeWithText("Office Mac", useUnmergedTree = true).performClick()
            runOnIdle {
                val connection = intents.single() as DevicesIntent.ConnectDevice
                assertEquals(device.id, connection.deviceId)
                assertEquals(device.name, connection.deviceName)
            }
        }

    @Config(qualifiers = "w700dp-h380dp-mdpi")
    @Test
    fun shrinkingToImeHeightRetainsTargetPasswordAndScrollableActions() =
        runComposeUiTest {
            val device = Device("a", "Office PC", DevicePlatform.Windows, true, null)
            val state = DevicesUiState(AccountUser("u", "demo@example.com", true, "en"), "self", listOf(device), "a")
            val height = mutableStateOf(300)
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    Box(Modifier.height(height.value.dp)) {
                        DeviceDiscovery(state, devicesStrings(false), {}, "a", {}, Modifier.fillMaxSize())
                    }
                }
            }
            onNodeWithContentDescription("Target device password").performScrollTo().performTextInput("kept-for-a")
            runOnIdle { height.value = 80 }
            onNodeWithContentDescription("Target device password")
                .performScrollTo()
                .assertIsDisplayed()
                .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("kept-for-a")))
            onNodeWithText("Connect").performScrollTo().assertIsDisplayed()
            onNodeWithText("Back to devices").performScrollTo().assertIsDisplayed()
            runOnIdle { height.value = 300 }
            onNodeWithContentDescription("Target device password")
                .performScrollTo()
                .assertIsDisplayed()
                .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("kept-for-a")))
            onNodeWithText("Office PC").performScrollTo().assertIsDisplayed()
        }

    @Test
    fun narrowNavigationUsesRequestedIdentityBeforeQueuedSelectionAndNeverSubstitutesRemovedDevice() =
        runComposeUiTest {
            val a = Device("a", "Remote A", DevicePlatform.Windows, true, null)
            val b = Device("b", "Remote B", DevicePlatform.Windows, true, null)
            val state = mutableStateOf(DevicesUiState(AccountUser("u", "demo@example.com", true, "en"), "self", listOf(a, b), "a"))
            setContent {
                var requested by remember { mutableStateOf<String?>("a") }
                AnkiAppRoot(darkTheme = false) {
                    DeviceDiscovery(state.value, devicesStrings(false), {}, requested, { requested = it }, Modifier.fillMaxSize())
                }
            }
            onNodeWithContentDescription("Target device password").performTextInput("secret-for-A")
            onNodeWithText("Back to devices").performClick()
            onNodeWithText("Remote B").performClick()
            onNodeWithText("Remote B").assertIsDisplayed()
            onNodeWithText("Remote A").assertDoesNotExist()
            onNodeWithContentDescription("Target device password")
                .assert(SemanticsMatcher.expectValue(SemanticsProperties.EditableText, AnnotatedString("")))
            runOnIdle { state.value = state.value.copy(devices = listOf(a)) }
            onNodeWithText("This device is no longer available. Return to your devices.").assertIsDisplayed()
            onNodeWithContentDescription("Target device password").assertDoesNotExist()
        }

    @Config(qualifiers = "w600dp-h760dp-mdpi")
    @Test
    fun switchingTargetClearsPasswordAndOfflineTargetCannotConnect() =
        runComposeUiTest {
            val a = Device("a", "Office PC", DevicePlatform.Windows, true, null)
            val b = Device("b", "Offline PC", DevicePlatform.Windows, false, null)
            val state = mutableStateOf(DevicesUiState(AccountUser("u", "demo@example.com", true, "en"), "self", listOf(a, b), "a"))
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    DeviceDetailPane(state.value, devicesStrings(false), {}, null, Modifier.fillMaxSize())
                }
            }
            onNodeWithContentDescription("Target device password").performTextInput("first-target-secret")
            runOnIdle { state.value = state.value.copy(selectedDeviceId = "b") }
            onNodeWithContentDescription(
                "Target device password",
            ).assert(SemanticsMatcher.expectValue(SemanticsProperties.EditableText, AnnotatedString("")))
            onNodeWithText("Connect").assertIsNotEnabled()
            runOnIdle { state.value = state.value.copy(selectedDeviceId = "a", currentDeviceId = "a") }
            onNodeWithContentDescription("Target device password").assertDoesNotExist()
        }
}
