package io.github.ankidesk.data

import android.os.Build
import io.github.ankidesk.domain.device.DevicePlatform

actual fun defaultDeviceName(): String = Build.MODEL.orEmpty().takeIf { it.isNotBlank() } ?: "AnkiDesk Android"

actual fun currentDevicePlatform(): DevicePlatform = DevicePlatform.Android
