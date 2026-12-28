@file:OptIn(kotlinx.cinterop.ExperimentalForeignApi::class)

package io.github.ankidesk.domain.session

import kotlinx.cinterop.alloc
import kotlinx.cinterop.memScoped
import kotlinx.cinterop.ptr
import platform.posix.CLOCK_MONOTONIC_RAW
import platform.posix.clock_gettime
import platform.posix.timespec

actual fun relayElapsedRealtimeMillis(): Long = memScoped {
    val time = alloc<timespec>()
    check(clock_gettime(CLOCK_MONOTONIC_RAW.toUInt(), time.ptr) == 0)
    time.tv_sec * 1_000L + time.tv_nsec / 1_000_000L
}
