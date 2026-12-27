package io.github.ankidesk.ui.app

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.feature.devices.HostAccessSaveState
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class HostAccessPreferencesTest {
    private val owner =
        SessionState.SignedIn(
            AccountUser("account-a", "test@example.com", true, "en"),
            "device-a",
            "https://one.example",
            1,
        )
    private val host =
        object : HostAgentController {
            override val hostStatus = MutableStateFlow(HostAgentStatus())

            override fun setAccessPassword(password: String) = Unit

            override fun setHostingEnabled(enabled: Boolean) = Unit

            override fun refreshHostReadiness() = Unit

            override suspend fun disconnectActiveGuest() = Unit
        }

    @Test
    fun malformedOptionalPolicyFailsClosed() {
        assertNull(decodeHostAccessRecord("optional"))
        assertNull(decodeHostAccessRecord("required\nshort"))
        assertNull(decodeHostAccessRecord("unexpected\n"))
    }

    @Test
    fun permanentPasswordAndPolicySurviveRestartAndStayScopedToTheAccount() =
        runTest {
            val values = mutableMapOf<String, String>()
            val vault =
                object : ConnectionPasswordVault {
                    override fun read(scope: String): String? = values[scope]

                    override fun write(scope: String, password: String?) {
                        if (password == null) values.remove(scope) else values[scope] = password
                    }
                }
            val preferences = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner) }
            val initial = preferences.wrap(host) { _, _ -> }
            initial.setAccessPassword("different-from-account-password")
            initial.setRequireAccessPassword(false)
            runCurrent()
            val restarted = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner.copy(authenticationEpoch = 2)) }
            var restored: Pair<String, Boolean>? = null
            restarted.restore(owner.copy(authenticationEpoch = 2)) { pass, required -> restored = pass to required }
            assertEquals("different-from-account-password" to false, restored)
            restarted.wrap(host) { _, _ -> }.setAccessPassword("")
            runCurrent()
            restarted.restore(owner.copy(authenticationEpoch = 2)) { pass, required -> restored = pass to required }
            assertEquals("" to false, restored)
            val other = owner.copy(serverUrl = "https://other.example")
            restarted.observe(other)
            restored = null
            restarted.restore(other) { pass, required -> restored = pass to required }
            assertNull(restored)
        }

    @Test
    fun toggleAfterFailedStartupRetriesAndAppliesBothFields() =
        runTest {
            val vault = TestHostVault()
            val prefs = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner) }
            vault.denyRead = true
            prefs.restore(owner) { _, _ -> error("Startup cannot load a locked item") }
            assertEquals(HostAccessSaveState.Failed, prefs.saveState.value)
            vault.denyRead = false
            assertTrue(prefs.restoreRequired.value)
            val applied = mutableListOf<Pair<String, Boolean>>()
            val controller = prefs.wrap(host) { password, required -> applied += password to required }
            controller.setRequireAccessPassword(false)
            runCurrent()
            assertEquals(listOf("fixture" to false), applied)
            assertEquals("optional\nfixture", vault.stored)
            assertFalse(prefs.restoreRequired.value)
            assertEquals(HostAccessSaveState.Idle, prefs.saveState.value)
            controller.setRequireAccessPassword(true)
            runCurrent()
            assertEquals("required\nfixture", vault.stored)
            assertEquals("fixture" to true, applied.last())
            assertEquals(2, vault.writeRequests)
        }

    @Test
    fun failedReadOrWriteIsVisibleAndDoesNotChangeThePolicyOrOverwritePassword() =
        runTest {
            val vault = TestHostVault()
            val prefs = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner) }
            var required = true
            val controller = prefs.wrap(host) { _, value -> required = value }
            vault.denyRead = true
            controller.setRequireAccessPassword(false)
            runCurrent()
            assertTrue(required)
            assertEquals(0, vault.writeRequests)
            assertEquals(HostAccessSaveState.Failed, prefs.saveState.value)
            vault.denyRead = false
            vault.denyWrite = true
            var stateAtWrite: HostAccessSaveState? = null
            vault.onWrite = { stateAtWrite = prefs.saveState.value }
            controller.setRequireAccessPassword(false)
            runCurrent()
            assertTrue(required)
            assertEquals("required\nfixture", vault.stored)
            assertEquals(HostAccessSaveState.Saving, stateAtWrite)
            assertTrue(prefs.restoreRequired.value)
            assertEquals(HostAccessSaveState.Failed, prefs.saveState.value)
            vault.denyWrite = false
            controller.setRequireAccessPassword(false)
            runCurrent()
            assertFalse(required)
            assertEquals(HostAccessSaveState.Idle, prefs.saveState.value)
        }

    @Test
    fun sessionChangeDuringReadOrWriteCannotApplyThePreviousPolicy() =
        runTest {
            for (switchAtRead in listOf(true, false)) {
                val vault = TestHostVault()
                val prefs = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner) }
                val changeAccount = { prefs.observe(owner.copy(authenticationEpoch = 2)) }
                if (switchAtRead) vault.onRead = changeAccount else vault.onWrite = changeAccount
                var applied = false
                prefs.wrap(host) { _, _ -> applied = true }.setRequireAccessPassword(false)
                runCurrent()
                assertFalse(applied)
                assertEquals(if (switchAtRead) 0 else 1, vault.writeRequests)
                assertEquals(HostAccessSaveState.Idle, prefs.saveState.value)
            }
        }

    @Test
    fun malformedRecordIsNeverTreatedAsAnEmptyPassword() =
        runTest {
            val vault = TestHostVault().apply { stored = "invalid" }
            val prefs = HostAccessPreferences({ vault }, backgroundScope).apply { observe(owner) }
            prefs.wrap(host) { _, _ -> error("not applied") }.setRequireAccessPassword(false)
            runCurrent()
            assertEquals(0, vault.writeRequests)
            assertEquals(HostAccessSaveState.Failed, prefs.saveState.value)
        }

    @Test
    fun failedVaultInitializationCannotBecomeAnInMemorySuccess() =
        runTest {
            val vault = TestHostVault()
            var available = false
            val prefs = HostAccessPreferences({ checkNotNull(vault.takeIf { available }) }, backgroundScope).apply { observe(owner) }
            val applied = mutableListOf<Pair<String, Boolean>>()
            val controller = prefs.wrap(host) { password, required -> applied += password to required }
            controller.setAccessPassword("replacement")
            runCurrent()
            assertEquals(HostAccessSaveState.Failed, prefs.saveState.value)
            assertTrue(applied.isEmpty())
            assertEquals(0, vault.writeRequests)
            available = true
            controller.setAccessPassword("replacement")
            runCurrent()
            assertEquals(listOf("replacement" to true), applied)
            assertEquals(HostAccessSaveState.Idle, prefs.saveState.value)
        }

    @Test
    fun explicitInMemoryModeKeepsEditsOnlyWithinTheSession() =
        runTest {
            val prefs = HostAccessPreferences({ null }, backgroundScope).apply { observe(owner) }
            val applied = mutableListOf<Pair<String, Boolean>>()
            val controller = prefs.wrap(host) { password, required -> applied += password to required }
            controller.setAccessPassword("fixture")
            controller.setRequireAccessPassword(true)
            runCurrent()
            assertEquals(listOf("fixture" to false, "fixture" to true), applied)
            prefs.observe(owner.copy(authenticationEpoch = 2))
            controller.setRequireAccessPassword(false)
            runCurrent()
            assertEquals("" to false, applied.last())
        }
}

private class TestHostVault : ConnectionPasswordVault {
    var stored = "required\nfixture"
    var writeRequests = 0
    var denyRead = false
    var denyWrite = false
    var onRead: () -> Unit = {}
    var onWrite: () -> Unit = {}

    override fun read(scope: String): String {
        onRead()
        check(!denyRead)
        return stored
    }

    override fun write(scope: String, password: String?) {
        writeRequests++
        onWrite()
        check(!denyWrite)
        stored = checkNotNull(password)
    }
}
