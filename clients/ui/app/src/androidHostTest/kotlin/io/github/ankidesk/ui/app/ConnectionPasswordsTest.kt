package io.github.ankidesk.ui.app

import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.feature.devices.DeviceConnectionTarget
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

class ConnectionPasswordsTest {
    @Test
    fun storedPasswordIsUsedOnlyInItsScopeAndClearedOnExplicitRejection() =
        runTest {
            val passwords = mutableMapOf<String, String>()
            val vault =
                object : ConnectionPasswordVault {
                    override fun read(scope: String): String? = passwords[scope]

                    override fun write(scope: String, password: String?) {
                        if (password == null) passwords.remove(scope) else passwords[scope] = password
                    }
                }
            var submitted: String? = null
            var result: ((ConnectionPasswordResult, String) -> Unit)? = null
            var authorized = true

            fun connections(server: String, account: String) =
                AppDeviceConnections(server, account, vault, { authorized }) { _, password, _, _, callback ->
                    submitted = password
                    result = callback
                    true
                }
            val target = DeviceConnectionTarget("desktop", "Desktop")
            val account = connections("https://server.example", "account-a")
            assertTrue(account.connect(target, "first-pass", remember = true, forceRelay = false))
            assertFalse(account.hasPassword(target.id)) // Not saved until CPace success.
            result!!.invoke(ConnectionPasswordResult.Accepted, submitted!!)
            assertTrue(account.hasPassword(target.id))
            assertFalse(connections("https://other.example", "account-a").hasPassword(target.id))
            assertFalse(connections("https://server.example", "account-b").hasPassword(target.id))
            assertFalse(account.hasPassword("another-device"))
            assertTrue(account.connect(target, "", remember = true, forceRelay = false))
            assertEquals("first-pass", submitted)
            assertTrue(account.hasPassword(target.id)) // An interrupted request has no password result.
            result!!.invoke(ConnectionPasswordResult.Rejected, submitted!!)
            assertFalse(account.hasPassword(target.id))
            assertTrue(account.connect(target, "", remember = true, forceRelay = false))
            assertEquals("", submitted)
            assertTrue(account.connect(target, "new-pass", remember = false, forceRelay = false))
            result!!.invoke(ConnectionPasswordResult.Accepted, submitted!!)
            assertFalse(account.hasPassword(target.id))
            assertTrue(account.connect(target, "new-pass", remember = true, forceRelay = false))
            authorized = false
            result!!.invoke(ConnectionPasswordResult.Accepted, submitted!!)
            assertNull(vault.read(connectionPasswordScope("https://server.example", "account-a", target.id)))
        }
}
