package io.github.ankidesk.data

import io.github.ankidesk.domain.device.DevicePlatform

expect fun defaultDeviceName(): String

expect fun currentDevicePlatform(): DevicePlatform
