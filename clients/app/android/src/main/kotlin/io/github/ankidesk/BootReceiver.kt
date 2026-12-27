package io.github.ankidesk

import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.data.AndroidSessionStore
import io.github.ankidesk.ui.app.AndroidAppContext
import io.github.ankidesk.ui.app.AndroidProcessRuntime

private const val BOOT_JOB = 4821
private const val START_TIMEOUT_MS = 30_000L

/** The receiver itself is the persisted opt-in. A normal install never starts on boot. */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED || !enabled(context)) return
        val job =
            JobInfo
                .Builder(BOOT_JOB, ComponentName(context, BootPresenceJob::class.java))
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
                .build()
        context.getSystemService(JobScheduler::class.java).schedule(job)
    }

    companion object {
        fun enabled(context: Context): Boolean =
            context.packageManager.getComponentEnabledSetting(ComponentName(context, BootReceiver::class.java)) ==
                PackageManager.COMPONENT_ENABLED_STATE_ENABLED

        fun setEnabled(context: Context, enabled: Boolean) {
            val state = if (enabled) PackageManager.COMPONENT_ENABLED_STATE_ENABLED else PackageManager.COMPONENT_ENABLED_STATE_DEFAULT
            context.packageManager.setComponentEnabledSetting(
                ComponentName(context, BootReceiver::class.java),
                state,
                PackageManager.DONT_KILL_APP,
            )
            if (!enabled) context.getSystemService(JobScheduler::class.java).cancel(BOOT_JOB)
        }
    }
}

/** Warm up the normal process runtime once; never launch an Activity, a transfer or screen capture. */
class BootPresenceJob : JobService() {
    private var startup: Job? = null

    override fun onStartJob(params: JobParameters): Boolean {
        if (params.jobId != BOOT_JOB || !BootReceiver.enabled(this)) return false
        startup =
            CoroutineScope(Dispatchers.Main).launch {
                try {
                    val saved = AndroidSessionStore(applicationContext).load()
                    if (saved.userId == null || saved.accessToken.isNullOrBlank() || saved.refreshToken.isNullOrBlank()) return@launch
                    if (!BootReceiver.enabled(applicationContext)) return@launch
                    AndroidAppContext.init(applicationContext)
                    withTimeoutOrNull(START_TIMEOUT_MS) {
                        AndroidProcessRuntime.graph.signalingService.connected
                            .first { it }
                    }
                } finally {
                    if (isActive) jobFinished(params, false)
                }
            }
        return true
    }

    override fun onStopJob(params: JobParameters): Boolean {
        startup?.cancel()
        return false
    }
}
