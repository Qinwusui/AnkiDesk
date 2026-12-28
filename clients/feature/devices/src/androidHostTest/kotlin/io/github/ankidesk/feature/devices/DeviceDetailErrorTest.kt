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
import io.github.ankidesk.domain.session.ConnectToDeviceUseCase
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionState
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
class DeviceDetailErrorTest {
    @Test fun errorArrivingAtImeHeightKeepsExactTargetDraftAndEscape() = errorLifecycle(80)

    @Test fun networkErrorAtNormalHeightCanBeScrolledBeforeShrinking() = errorLifecycle(350)

    private fun errorLifecycle(errorArrivalHeight: Int) =
        runComposeUiTest {
            val fixture = DetailErrorFixture()
            val height = mutableStateOf(350)

            fun assertDraftAndActions() {
                val back = onNodeWithText("Back to devices")
                if (runCatching { back.assertIsDisplayed() }.isFailure) back.performScrollTo().assertIsDisplayed()
                onNodeWithText("Office PC").assertExists()
                onNodeWithText("Connect").performScrollTo().assertIsDisplayed()
                onNodeWithContentDescription("Target device password")
                    .performScrollTo()
                    .assertIsDisplayed()
                    .assert(SemanticsMatcher.expectValue(SemanticsProperties.InputText, AnnotatedString("retained-detail-draft")))
            }
            try {
                setContent {
                    AnkiAppRoot(darkTheme = false, formFactor = AnkiFormFactor.Mobile) {
                        Box(Modifier.height(height.value.dp)) { DevicesScreen(fixture.store, false, {}, false, {}) }
                    }
                }
                onAllNodesWithText("Devices")[0].performClick()
                onNodeWithText("Office PC").performClick()
                onNodeWithContentDescription("Target device password").performScrollTo().performTextInput("retained-detail-draft")
                runOnIdle { height.value = errorArrivalHeight }
                assertDraftAndActions()
                runOnIdle {
                    fixture.showError = true
                    fixture.store.dispatch(DevicesIntent.Refresh)
                }
                assertEquals(DeviceIssue.Refresh, fixture.store.state.value.issue)
                val error = "Unable to refresh devices. Check your network and retry."
                assertDraftAndActions()
                onNodeWithText(error).performScrollTo().assertIsDisplayed()
                runOnIdle { height.value = 80 }
                assertDraftAndActions()
                runOnIdle {
                    fixture.showError = false
                    fixture.store.dispatch(DevicesIntent.Refresh)
                }
                onNodeWithText(error).assertDoesNotExist()
                assertDraftAndActions()
                runOnIdle { height.value = 350 }
                assertDraftAndActions()
                onNodeWithText("Connect").performScrollTo().performClick()
                runOnIdle { assertEquals("remote" to "retained-detail-draft", fixture.connected) }
            } finally {
                fixture.close()
            }
        }
}

private class DetailErrorFixture {
    var showError = false
    var connected: Pair<String, String>? = null
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
    private val user = AccountUser("u", "demo@example.com", true, "en")
    private val device = Device("remote", "Office PC", DevicePlatform.Windows, true, null)
    private val repo =
        object : DeviceRepository {
            override fun observeDevices() = MutableStateFlow(listOf(device))

            override suspend fun refreshDevices() {
                if (showError) {
                    throw AnkiException(
                        AnkiError.Network("Unable to refresh devices. Please check your connection and try again. ".repeat(20)),
                    )
                }
            }

            override suspend fun ensureCurrentDeviceRegistered() = Device("self", "This phone", DevicePlatform.Android, true, null)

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
    private val controller =
        object : RemoteControlController {
            override val sessionState = MutableStateFlow(RemoteSessionState())

            override suspend fun connect(targetDeviceId: String, targetDeviceName: String, accessPassword: String, forceRelay: Boolean) {
                connected = targetDeviceId to accessPassword
            }

            override fun sendInput(command: RemoteInputCommand) = Unit

            override suspend fun disconnect(reason: String) = Unit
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
            connectToDevice = ConnectToDeviceUseCase(controller),
            heartbeatIntervalMs = 0,
            scope = scope,
        )

    fun close() {
        store.close()
        scope.cancel()
    }
}
