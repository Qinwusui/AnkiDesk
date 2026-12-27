package io.github.ankidesk

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.app.AndroidProcessRuntime

private const val SESSION_CHANNEL = "remote-session"
private const val SESSION_NOTIFICATION_ID = 4820
private const val ACTION_DISCONNECT = "io.github.ankidesk.action.DISCONNECT_SESSION"

/** Keeps an active remote-control session alive while switching apps or rotating. */
class SessionForegroundService : Service() {
    private val serviceScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_DISCONNECT) {
            serviceScope.launch {
                runCatching { AndroidProcessRuntime.graph.disconnectRemoteSession() }
            }
            stopSelf()
            return START_NOT_STICKY
        }
        val state = currentState
        if (state == null || state.phase == RemoteSessionPhase.Idle) {
            stopSelf()
            return START_NOT_STICKY
        }
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(
            NotificationChannel(SESSION_CHANNEL, "AnkiDesk · 远程控制", NotificationManager.IMPORTANCE_LOW),
        )
        startForeground(SESSION_NOTIFICATION_ID, buildNotification(this, state), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        started = true
        return START_NOT_STICKY
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        serviceScope.launch {
            runCatching { AndroidProcessRuntime.graph.disconnectRemoteSession() }
        }
        stopSelf()
    }

    override fun onDestroy() {
        started = false
        serviceScope.cancel()
        super.onDestroy()
    }

    companion object {
        @Volatile
        private var currentState: RemoteSessionState? = null

        @Volatile
        private var started = false

        private fun buildNotification(context: Context, state: RemoteSessionState): Notification {
            val openIntent =
                Intent(context, SessionActivity::class.java)
                    .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
            val openPending =
                PendingIntent.getActivity(
                    context,
                    SESSION_NOTIFICATION_ID,
                    openIntent,
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                )
            val disconnectIntent = Intent(context, SessionForegroundService::class.java).setAction(ACTION_DISCONNECT)
            val disconnectPending =
                PendingIntent.getService(
                    context,
                    SESSION_NOTIFICATION_ID + 1,
                    disconnectIntent,
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                )
            val zh = context.resources.configuration.locales[0].language == "zh"
            val peer = state.peerDeviceName.ifBlank { state.peerDeviceId.orEmpty() }
            val title =
                if (zh) {
                    if (peer.isNotBlank()) "AnkiDesk · 正在远控 $peer" else "AnkiDesk · 远程会话"
                } else {
                    if (peer.isNotBlank()) "AnkiDesk · Controlling $peer" else "AnkiDesk · Remote session"
                }
            val detail =
                when (state.phase) {
                    RemoteSessionPhase.Active -> {
                        state.roundTripTimeMillis?.let { "${it} ms" }
                            ?: if (zh) "会话已连接" else "Session active"
                    }

                    RemoteSessionPhase.Reconnecting -> {
                        if (zh) "正在重连…" else "Reconnecting…"
                    }

                    RemoteSessionPhase.Failed -> {
                        if (zh) "连接已中断" else "Connection interrupted"
                    }

                    else -> {
                        if (zh) "正在连接…" else "Connecting…"
                    }
                }
            return Notification
                .Builder(context, SESSION_CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_upload_done)
                .setContentTitle(title)
                .setContentText(detail)
                .setContentIntent(openPending)
                .setOnlyAlertOnce(true)
                .setOngoing(true)
                .addAction(Notification.Action.Builder(null, if (zh) "断开" else "Disconnect", disconnectPending).build())
                .build()
        }

        internal fun update(context: Context, state: RemoteSessionState) {
            val active = state.takeIf { it.phase != RemoteSessionPhase.Idle }
            if (active?.phase == currentState?.phase &&
                active?.peerDeviceName == currentState?.peerDeviceName &&
                active?.roundTripTimeMillis == currentState?.roundTripTimeMillis
            ) {
                return
            }
            currentState = active
            val intent = Intent(context, SessionForegroundService::class.java)
            when {
                active == null -> context.stopService(intent)
                started -> context.getSystemService(NotificationManager::class.java).notify(SESSION_NOTIFICATION_ID, buildNotification(context, active))
                else -> runCatching { context.startForegroundService(intent) }
            }
        }
    }
}
