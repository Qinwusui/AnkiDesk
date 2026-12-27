package io.github.ankidesk.ui.app

import kotlinx.coroutines.*
import kotlinx.coroutines.flow.first
import okio.FileSystem
import okio.Path.Companion.toPath
import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.InMemorySessionStore
import io.github.ankidesk.data.PersistedSession
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.signaling.KtorSignalingService
import kotlin.uuid.Uuid

/** Standalone simulator only. Never send credentials to the deployment or use the user's keychain. */
fun accountProbe(port: Int, codeFile: String, report: (String) -> Unit) {
    CoroutineScope(Dispatchers.Default).launch {
        val result = runCatching {
            withTimeout(22000) {
                val store = InMemorySessionStore(PersistedSession(serverUrl = "http://127.0.0.1:$port"))
                val data = AnkiDataContainer(createPlatformDatabase(), store, deviceNameProvider = { "iOS test" })
                val email = "ios-${Uuid.random()}@example.invalid"
                val password = Uuid.random().toString()
                val signaling = KtorSignalingService(data)
                try {
                    data.authRepository.register(email, password, "en")
                    report("registered")
                    val path = codeFile.toPath()
                    while (!FileSystem.SYSTEM.exists(path)) delay(100)
                    val code = FileSystem.SYSTEM.read(path) { readUtf8() }
                    data.authRepository.verifyEmail(email, code)
                    report("verified")
                    data.authRepository.logout()
                    data.authRepository.login(email, password)
                    report("signed in")
                    val me = data.deviceRepository.ensureCurrentDeviceRegistered()
                    check(me.platform == DevicePlatform.Ios && me.connectCode.length == 9)
                    data.deviceRepository.refreshDevices()
                    data.deviceRepository.observeDevices().first { devices -> devices.any { it.id == me.id } }
                    report("registered device and cached list")
                    signaling.start()
                    signaling.connected.first { it }
                    report("signaling connected")
                    signaling.stop()
                    data.authRepository.logout()
                } finally { signaling.stop(); data.close() }
            }
        }
        report(result.exceptionOrNull()?.let { "FAIL: ${it::class.simpleName}" } ?: "PASS")
    }
}
