package io.github.ankidesk.host.android

import android.content.Context
import android.graphics.Point
import android.hardware.display.DisplayManager
import android.view.Display

@Suppress("DEPRECATION")
internal fun AndroidDisplayGeometry.Companion.read(context: Context): AndroidDisplayGeometry {
    val display = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
    val point = Point()
    display.getRealSize(point)
    return AndroidDisplayGeometry(point.x.coerceAtLeast(2), point.y.coerceAtLeast(2), display.rotation)
}
