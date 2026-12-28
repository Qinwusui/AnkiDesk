package io.github.ankidesk.feature.devices

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.v2.runComposeUiTest
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.auth.LogoutUseCase
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.DeviceRepository
import io.github.ankidesk.domain.device.EnsureCurrentDeviceUseCase
import io.github.ankidesk.domain.device.HeartbeatDeviceUseCase
import io.github.ankidesk.domain.device.ObserveDevicesUseCase
import io.github.ankidesk.domain.device.RefreshDevicesUseCase
import io.github.ankidesk.domain.device.RevokeDeviceUseCase
import io.github.ankidesk.domain.session.ConfigureHostAgentUseCase
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.ObserveHostStatusUseCase
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import io.github.ankidesk.ui.designsystem.AnkiFormFactor
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w900dp-h420dp-mdpi")
class HostSettingsResponsiveTest {
    @Test
    @Config(qualifiers = "w440dp-h680dp-mdpi")
    fun hostPasswordSaveDisablesEditsShowsErrorsAndAllowsRetry() =
        runComposeUiTest {
            val fixture = HostingFixture()
            val saveState = mutableStateOf(HostAccessSaveState.Idle)
            try {
                setContent {
                    AnkiAppRoot(darkTheme = false, formFactor = AnkiFormFactor.Mobile) {
                        DevicesScreen(fixture.store, false, {}, false, {}, hostAccessSaveState = saveState.value)
                    }
                }
                val toggle = onNodeWithContentDescription("Require this device’s access password")
                toggle.performScrollTo().assertIsOff().performClick()
                toggle.assertIsOn()
                val field = onNodeWithContentDescription("Set access password")
                field.performScrollTo().performTextInput("fixture")
                val save = onNodeWithText("Save password")
                save.performScrollTo().performClick()
                onNodeWithContentDescription("Access password saved").performTextInput("replacement")
                runOnIdle { saveState.value = HostAccessSaveState.Saving }
                toggle.assertIsNotEnabled()
                save.assertIsNotEnabled()
                onNodeWithText("Clear access password").assertIsNotEnabled()
                onNodeWithText("Saving…").performScrollTo().assertIsDisplayed()
                runOnIdle { saveState.value = HostAccessSaveState.Failed }
                onNodeWithText("Could not load or save", substring = true).performScrollTo().assertIsDisplayed()
                save.assertIsEnabled()
                toggle.performScrollTo().assertIsOn().performClick()
                runOnIdle { saveState.value = HostAccessSaveState.Idle }
                toggle.assertIsOff()
                onNodeWithText("Could not load or save", substring = true).assertDoesNotExist()
            } finally {
                fixture.close()
            }
        }

    @Test fun hostingDraftAndSaveSurviveFull80dpConstraint() = hostShrinkRestore(80)

    @Test fun hostingDraftAndSaveSurviveFull114dpConstraint() = hostShrinkRestore(114)

    @Test fun hostingDraftRemainsReachableWithErrorAtFull80dpHeight() = hostShrinkRestore(80, true)

    private fun hostShrinkRestore(constrainedHeight: Int, showError: Boolean = false) =
        runComposeUiTest {
            val fixture = HostingFixture(showError)
            val height = mutableStateOf(350)
            try {
                setContent {
                    AnkiAppRoot(darkTheme = false, formFactor = AnkiFormFactor.Mobile) {
                        Box(Modifier.height(height.value.dp)) { DevicesScreen(fixture.store, false, {}, false, {}) }
                    }
                }
                onNodeWithContentDescription("Set access password").performScrollTo().performTextInput("kept-host-draft")
                runOnIdle { height.value = constrainedHeight }
                onNodeWithContentDescription("Set access password")
                    .performScrollTo()
                    .assertIsDisplayed()
                    .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("kept-host-draft")))
                onNodeWithText("Save password").performScrollTo().assertIsDisplayed()
                val navigation = onAllNodesWithText("Devices")[0]
                if (runCatching { navigation.assertIsDisplayed() }.isFailure) navigation.performScrollTo().assertIsDisplayed()
                runOnIdle { height.value = 350 }
                onNodeWithContentDescription("Set access password")
                    .performScrollTo()
                    .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("kept-host-draft")))
                onNodeWithText("Save password").performScrollTo().performClick()
                runOnIdle { assertEquals("kept-host-draft", fixture.savedPassword) }
            } finally {
                fixture.close()
            }
        }

    @Test fun settingsActionAndNavigationRemainReachableAtFull80dpHeight() =
        runComposeUiTest {
            val fixture = HostingFixture()
            val height = mutableStateOf(350)
            var themeChanges = 0
            try {
                setContent {
                    AnkiAppRoot(darkTheme = false, formFactor = AnkiFormFactor.Mobile) {
                        Box(Modifier.height(height.value.dp)) { DevicesScreen(fixture.store, false, {}, false, { themeChanges++ }) }
                    }
                }
                onAllNodesWithText("Settings")[0].performClick()
                runOnIdle { height.value = 80 }
                onNodeWithText("Use dark").performScrollTo().assertIsDisplayed().performClick()
                runOnIdle { assertEquals(1, themeChanges) }
                onAllNodesWithText("Devices")[0].performScrollTo().assertIsDisplayed().performClick()
                onAllNodesWithText("Devices")[0].assertIsDisplayed()
            } finally {
                fixture.close()
            }
        }
}

private class HostingFixture(private val showError: Boolean = false) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
    private val user = AccountUser("u", "demo@example.com", true, "en")
    private val device = Device("self", "This phone", DevicePlatform.Android, true, null)
    private val repo =
        object : DeviceRepository {
            override fun observeDevices() = MutableStateFlow(listOf(device))

            override suspend fun refreshDevices() {
                if (showError) {
                    throw AnkiException(
                        AnkiError.Network("Unable to refresh devices. Please check your connection and try again. ".repeat(5)),
                    )
                }
            }

            override suspend fun ensureCurrentDeviceRegistered() = device

            override suspend fun sendHeartbeat() = Unit

            override suspend fun markCurrentDeviceOffline() = Unit

            override suspend fun revokeDevice(deviceId: String) = Unit
        }
    private val auth =
        object : AuthRepository {
            override fun observeSession() = MutableStateFlow<SessionState>(SessionState.SignedIn(user, "self", "http://demo"))

            override suspend fun register(email: String, password: String, locale: String, captchaToken: String?) = Unit

            override suspend fun verifyEmail(email: String, code: String) = user

            override suspend fun login(email: String, password: String) = user

            override suspend fun logout() = Unit

            override suspend fun setServerUrl(serverUrl: String) = Unit
        }
    var savedPassword = ""
    private val host =
        object : HostAgentController {
            override val hostStatus = MutableStateFlow(HostAgentStatus())

            override fun setAccessPassword(password: String) {
                savedPassword = password
                hostStatus.value = hostStatus.value.copy(hasAccessPassword = password.isNotEmpty())
            }

            override fun setRequireAccessPassword(required: Boolean) {
                hostStatus.value = hostStatus.value.copy(requireAccessPassword = required)
            }

            override fun setHostingEnabled(enabled: Boolean) = Unit

            override fun refreshHostReadiness() = Unit

            override suspend fun disconnectActiveGuest() = Unit
        }
    val store =
        DevicesStore(
            user,
            "self",
            ObserveDevicesUseCase(repo),
            EnsureCurrentDeviceUseCase(repo),
            RefreshDevicesUseCase(repo),
            HeartbeatDeviceUseCase(repo),
            RevokeDeviceUseCase(repo),
            LogoutUseCase(auth),
            observeHostStatus = ObserveHostStatusUseCase(host),
            configureHostAgent = ConfigureHostAgentUseCase(host),
            canHostLocally = true,
            heartbeatIntervalMs = 0,
            scope = scope,
        )

    fun close() {
        store.close()
        scope.cancel()
    }
}
