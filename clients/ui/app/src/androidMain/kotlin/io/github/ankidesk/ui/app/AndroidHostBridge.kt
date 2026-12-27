package io.github.ankidesk.ui.app

import android.content.Intent
import io.github.ankidesk.host.android.AndroidHostPlatformAdapter

/** Bridges Activity permission launchers (`MediaProjection`, Accessibility) with `:host:android`. */
object AndroidHostBridge {
    @Volatile
    private var adapter: AndroidHostPlatformAdapter? = null

    @Volatile
    private var requestScreenCaptureAction: (() -> Unit)? = null

    @Volatile
    private var openAccessibilityAction: (() -> Unit)? = null

    @Volatile
    private var readinessRefresher: (() -> Unit)? = null

    fun ensureAdapter(): AndroidHostPlatformAdapter =
        adapter ?: synchronized(this) {
            adapter ?: AndroidHostPlatformAdapter(AndroidAppContext.requireContext()).also { created ->
                created.setAvailabilityListener { readinessRefresher?.invoke() }
                adapter = created
            }
        }

    private var activityOwner: Any? = null

    fun registerActivityActions(owner: Any, onRequestCapture: () -> Unit, onOpenAccessibility: () -> Unit) {
        activityOwner = owner
        requestScreenCaptureAction = onRequestCapture
        openAccessibilityAction = onOpenAccessibility
        ensureAdapter()
    }

    fun clearActivityActions(owner: Any) {
        if (activityOwner !== owner) return
        activityOwner = null
        requestScreenCaptureAction = null
        openAccessibilityAction = null
    }

    fun onMediaProjectionResult(resultCode: Int, data: Intent?) {
        ensureAdapter().setMediaProjectionGrant(resultCode, data)
        readinessRefresher?.invoke()
    }

    fun notifyReadinessChanged() {
        readinessRefresher?.invoke()
    }

    internal fun bindReadinessRefresher(refresher: (() -> Unit)?) {
        readinessRefresher = refresher
    }

    internal fun triggerScreenCapturePrompt() {
        requestScreenCaptureAction?.invoke()
    }

    internal fun triggerOpenAccessibilitySettings() {
        openAccessibilityAction?.invoke()
    }
}
