package io.github.ankidesk.domain.session

actual fun relayElapsedRealtimeMillis(): Long = android.os.SystemClock.elapsedRealtime()
