package io.github.ankidesk.data

import platform.UIKit.UIDevice
import io.github.ankidesk.domain.device.DevicePlatform

actual fun defaultDeviceName(): String = UIDevice.currentDevice.name.takeIf { it.isNotBlank() } ?: "AnkiDesk iOS"

actual fun currentDevicePlatform(): DevicePlatform = DevicePlatform.Ios
