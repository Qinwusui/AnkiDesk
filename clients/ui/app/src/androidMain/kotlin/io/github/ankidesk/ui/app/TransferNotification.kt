package io.github.ankidesk.ui.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder

private const val CHANNEL = "file-transfer"
private const val NOTIFICATION = 4812
private val activePhases =
    setOf(TransferPhase.Indexing, TransferPhase.Connecting, TransferPhase.Transferring, TransferPhase.Checking, TransferPhase.Waiting)

/** Data-sync only. Never starts screen capture or requests storage access in the background. */
class TransferNotification : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val task = current
        if (task == null) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent?.action == "pause" && intent.getStringExtra("id") == task.id) {
            AndroidProcessRuntime.graph.transfers.value
                ?.act(task.id, TransferAction.Pause)
            stopSelf()
            return START_NOT_STICKY
        }
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(CHANNEL, "AnkiDesk · 文件传输", NotificationManager.IMPORTANCE_LOW))
        startForeground(NOTIFICATION, notification(this, task), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        started = true
        return START_NOT_STICKY
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        current?.let {
            AndroidProcessRuntime.graph.transfers.value
                ?.act(it.id, TransferAction.Pause)
        }
        stopSelf()
    }

    override fun onDestroy() {
        started = false
        super.onDestroy()
    }

    companion object {
        @Volatile private var current: FileTask? = null

        @Volatile private var started = false

        private fun notification(context: Context, task: FileTask): Notification {
            val pause =
                PendingIntent.getService(
                    context,
                    task.id.hashCode(),
                    Intent(context, TransferNotification::class.java).setAction("pause").putExtra("id", task.id),
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                )
            val open =
                PendingIntent.getActivity(
                    context,
                    1,
                    requireNotNull(
                        context.packageManager.getLaunchIntentForPackage(context.packageName),
                    ).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                    PendingIntent.FLAG_IMMUTABLE,
                )
            val zh =
                context.resources.configuration.locales[0]
                    .language == "zh"
            val title =
                if (task.outgoing) {
                    if (zh) "正在发送" else "Sending"
                } else {
                    if (zh) "正在接收" else "Receiving"
                }
            return Notification
                .Builder(context, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle("AnkiDesk · $title")
                .setContentText("${humanBytes(task.bytes)} / ${humanBytes(task.total)} · ${humanBytes(task.speed)}/s")
                .setContentIntent(open)
                .setOnlyAlertOnce(true)
                .setOngoing(true)
                .setProgress(100, (task.bytes.toDouble() * 100 / task.total.coerceAtLeast(1)).toInt(), task.total == 0L)
                .addAction(Notification.Action.Builder(null, if (zh) "暂停" else "Pause", pause).build())
                .build()
        }

        internal fun update(context: Context, task: FileTask?) {
            val running = task?.takeIf { it.phase in activePhases }
            if (running == current) return
            current = running
            val intent = Intent(context, TransferNotification::class.java)
            when {
                running == null -> context.stopService(intent)
                started -> context.getSystemService(NotificationManager::class.java).notify(NOTIFICATION, notification(context, running))
                else -> runCatching { context.startForegroundService(intent) }
            }
        }
    }
}
