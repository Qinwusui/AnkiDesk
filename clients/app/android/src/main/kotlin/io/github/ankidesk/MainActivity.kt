package io.github.ankidesk

import android.Manifest
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.util.Log
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import org.json.JSONObject
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.ui.app.AndroidAppContext
import io.github.ankidesk.ui.app.AndroidFileShares
import io.github.ankidesk.ui.app.AndroidHostBridge
import io.github.ankidesk.ui.app.AndroidProcessRuntime
import io.github.ankidesk.ui.app.AnkiAppGraph
import io.github.ankidesk.ui.app.App
import io.github.ankidesk.ui.app.LocalAppChinese
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiSwitch
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

private const val CONNECT_DELAY_MS = 1_500L

private data class AndroidBootstrapExtras(
    val serverUrl: String,
    val email: String,
    val password: String,
    val accessPassword: String,
    val enableHost: Boolean,
    val connectDeviceId: String,
    val connectDeviceName: String,
    val connectCode: String,
    val forceRelay: Boolean,
)

class MainActivity : ComponentActivity() {
    private val projectionLauncher =
        registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
            AndroidHostBridge.onMediaProjectionResult(result.resultCode, result.data)
        }

    private val notificationLauncher =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { _ ->
            launchProjectionConsent()
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        AndroidAppContext.init(applicationContext)
        if (savedInstanceState == null) AndroidFileShares.offer(intent)
        Log.i(
            "AnkiDeskActivity",
            "create activity=${System.identityHashCode(this)} graph=${System.identityHashCode(AndroidProcessRuntime.graph)}",
        )
        AndroidHostBridge.registerActivityActions(
            owner = this,
            onRequestCapture = ::requestScreenCapture,
            onOpenAccessibility = ::openAccessibilitySettings,
        )
        enableEdgeToEdge()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContent {
            val graph = remember { AndroidProcessRuntime.graph }
            val remoteSession by graph.observeRemoteSession().collectAsState()
            val bootstrap =
                remember(intent) {
                    if ((applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
                        readIsolatedInteropBootstrap() ?: parseBootstrapExtras(intent)
                    } else {
                        null
                    }
                }
            LaunchedEffect(remoteSession.phase, remoteSession.peerDeviceName, remoteSession.peerDeviceId) {
                SessionForegroundService.update(applicationContext, remoteSession)
            }
            val hasSession = remoteSession.phase != RemoteSessionPhase.Idle
            LaunchedEffect(hasSession, remoteSession.sessionId) {
                if (hasSession) {
                    startActivity(
                        Intent(this@MainActivity, SessionActivity::class.java)
                            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
                    )
                }
            }
            LaunchedEffect(graph, bootstrap) {
                if (bootstrap != null) applyAndroidBootstrap(graph, bootstrap)
            }
            App(
                graph = graph,
                renderRemoteSession = false,
                platformSettings = {
                    AndroidStartupCard()
                    AndroidDownloadFolderCard(graph)
                },
            )
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        AndroidFileShares.offer(intent)
    }

    override fun onResume() {
        super.onResume()
        AndroidHostBridge.notifyReadinessChanged()
    }

    override fun onDestroy() {
        Log.i(
            "AnkiDeskActivity",
            "destroy activity=${System.identityHashCode(
                this,
            )} finishing=$isFinishing graph=${System.identityHashCode(AndroidProcessRuntime.graph)}",
        )
        AndroidHostBridge.clearActivityActions(this)
        super.onDestroy()
    }

    // Only the separate debug package can consume a one-use file seeded into its private sandbox.
    private fun readIsolatedInteropBootstrap(): AndroidBootstrapExtras? {
        if (!packageName.endsWith(".interop")) return null
        val file = filesDir.resolve("interop-bootstrap.json")
        if (!file.isFile || file.length() !in 1..8192) return null
        val raw = file.readText()
        if (!file.delete()) return null
        return runCatching {
            val config = JSONObject(raw)
            AndroidBootstrapExtras(
                serverUrl = config.optString("serverUrl"),
                email = config.optString("email"),
                password = config.optString("password"),
                accessPassword = config.optString("accessPassword"),
                enableHost = config.optBoolean("enableHost"),
                connectDeviceId = config.optString("connectDeviceId"),
                connectDeviceName = config.optString("connectDeviceName"),
                connectCode = config.optString("connectCode"),
                forceRelay = config.optBoolean("forceRelay"),
            )
        }.getOrNull()
    }

    private fun requestScreenCapture() {
        val needsNotificationPerm =
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        if (needsNotificationPerm) {
            notificationLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        } else {
            launchProjectionConsent()
        }
    }

    private fun launchProjectionConsent() {
        val mgr = getSystemService(MediaProjectionManager::class.java)
        val intent =
            if (Build.VERSION.SDK_INT >= 34) {
                mgr.createScreenCaptureIntent(MediaProjectionConfig.createConfigForDefaultDisplay())
            } else {
                mgr.createScreenCaptureIntent()
            }
        projectionLauncher.launch(intent)
    }

    private fun openAccessibilitySettings() {
        val intent = Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        startActivity(intent)
    }
}

@Composable
private fun AndroidStartupCard() {
    val context = LocalContext.current
    val isZh = LocalAppChinese.current
    val title = if (isZh) "开机自启" else "Start after reboot"
    var enabled by remember { mutableStateOf(BootReceiver.enabled(context)) }
    var failed by remember { mutableStateOf(false) }
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
                AnkiText(title, modifier = Modifier.weight(1f), style = AnkiTheme.typography.label)
                AnkiSwitch(
                    checked = enabled,
                    accessibilityLabel = title,
                    onCheckedChange = { value ->
                        failed = runCatching { BootReceiver.setEnabled(context, value) }.isFailure
                        enabled = BootReceiver.enabled(context)
                        if (enabled != value) failed = true
                    },
                )
            }
            AnkiText(
                if (isZh) {
                    "重启联网后尝试恢复在线，不自动共享屏幕。后台运行受系统限制。"
                } else {
                    "Try to reconnect after reboot without sharing the screen. Background limits apply."
                },
                color = AnkiTheme.colors.textSecondary,
            )
            if (failed) AnkiText(if (isZh) "更改失败，请重试。" else "Could not save. Try again.", color = AnkiTheme.colors.danger)
        }
    }
}

@Composable
private fun AndroidDownloadFolderCard(graph: AnkiAppGraph) {
    val context = LocalContext.current
    val isZh = LocalAppChinese.current
    var customUri by remember(graph) { mutableStateOf(graph.clientPreferences.customDownloadUri) }
    val picker =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri ->
            if (uri != null) {
                val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                runCatching { context.contentResolver.takePersistableUriPermission(uri, flags) }
                val value = uri.toString()
                graph.clientPreferences.customDownloadUri = value
                customUri = value
            }
        }
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            AnkiText(if (isZh) "文件接收目录" else "File download folder", style = AnkiTheme.typography.label)
            AnkiText(
                customUri ?: "Download/AnkiDesk",
                color = AnkiTheme.colors.textSecondary,
            )
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AnkiButton(
                    if (isZh) "自定义接收目录" else "Choose folder",
                    { picker.launch(null) },
                    variant = AnkiButtonVariant.Secondary,
                )
                if (customUri != null) {
                    AnkiButton(
                        if (isZh) "恢复默认" else "Reset default",
                        {
                            graph.clientPreferences.customDownloadUri = null
                            customUri = null
                        },
                        variant = AnkiButtonVariant.Secondary,
                    )
                }
            }
        }
    }
}

private fun parseBootstrapExtras(intent: Intent?): AndroidBootstrapExtras? {
    val email = intent?.getStringExtra("ankidesk_email")?.trim().orEmpty()
    val password = intent?.getStringExtra("ankidesk_password")?.trim().orEmpty()
    val serverUrl = intent?.getStringExtra("ankidesk_server_url")?.trim().orEmpty()
    val result =
        if (email.isBlank() && serverUrl.isBlank()) {
            null
        } else {
            AndroidBootstrapExtras(
                serverUrl = serverUrl,
                email = email,
                password = password,
                accessPassword = intent?.getStringExtra("ankidesk_access_password")?.trim().orEmpty(),
                enableHost = intent?.getBooleanExtra("ankidesk_enable_host", false) ?: false,
                connectDeviceId = intent?.getStringExtra("ankidesk_connect_device_id")?.trim().orEmpty(),
                connectDeviceName = intent?.getStringExtra("ankidesk_connect_device_name")?.trim().orEmpty(),
                connectCode = intent?.getStringExtra("ankidesk_connect_code")?.trim().orEmpty(),
                forceRelay = intent?.getBooleanExtra("ankidesk_force_relay", false) ?: false,
            )
        }
    return result
}

private suspend fun applyAndroidBootstrap(graph: AnkiAppGraph, cfg: AndroidBootstrapExtras) {
    runCatching {
        if (cfg.serverUrl.isNotBlank()) graph.updateServerUrl(cfg.serverUrl)
        if (cfg.email.isNotBlank() && cfg.password.isNotBlank()) {
            graph.login(cfg.email, cfg.password)
            val dev = graph.ensureCurrentDevice()
            Log.w("AnkiDeskLive", "Registered Android device id=${dev.id} name=${dev.name}")
        }
        if (cfg.accessPassword.isNotBlank()) graph.configureHostAgent.setPassword(cfg.accessPassword)
        if (cfg.enableHost) graph.configureHostAgent.setEnabled(true)
        if (cfg.connectCode.isNotBlank()) {
            graph.authorizationReady.first { it != null }
            delay(CONNECT_DELAY_MS)
            Log.w("AnkiDeskLive", "Connecting Android controller by code")
            graph.connectByCode(cfg.connectCode, cfg.accessPassword)
        } else if (cfg.connectDeviceId.isNotBlank()) {
            graph.authorizationReady.first { it != null }
            delay(CONNECT_DELAY_MS)
            val targetName = cfg.connectDeviceName.ifBlank { cfg.connectDeviceId }
            Log.w("AnkiDeskLive", "Connecting Android controller to $targetName (${cfg.connectDeviceId})")
            graph.connectToDevice(cfg.connectDeviceId, targetName, cfg.accessPassword, cfg.forceRelay)
        }
    }.onFailure { err ->
        Log.e("AnkiDeskLive", "Android bootstrap error: ${err.message}", err)
    }
}
