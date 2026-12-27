package io.github.ankidesk.buildlogic

import org.gradle.api.Project

/**
 * Apple targets need a full Xcode install, not just the command line tools.
 * Override the detection with -Pankidesk.ios=true or -Pankidesk.ios=false.
 */
fun Project.iosTargetsEnabled(): Boolean {
    val override = providers.gradleProperty("ankidesk.ios").orNull
    return when {
        override != null -> override.toBoolean()
        !System.getProperty("os.name").startsWith("Mac") -> false
        else -> xcodeIsInstalled()
    }
}

private fun Project.xcodeIsInstalled(): Boolean =
    runCatching {
        providers
            .exec {
                commandLine("/usr/bin/xcodebuild", "-version")
                isIgnoreExitValue = true
            }.result
            .get()
            .exitValue == 0
    }.getOrDefault(false)
