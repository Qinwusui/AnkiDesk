package io.github.ankidesk.ui.app

import android.content.Context

object AndroidAppContext {
    private var appContext: Context? = null

    fun init(context: Context) {
        appContext = context.applicationContext
    }

    internal fun requireContext(): Context = requireNotNull(appContext) { "AndroidAppContext.init(context) must be called first" }
}
