pluginManagement {
    includeBuild("build-logic")
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "AnkiDesk"

include(":core:proto")
include(":core:crypto")
include(":core:domain")
include(":core:database")
include(":core:data")
include(":core:signaling")
include(":core:webrtc")
include(":host:core")
include(":host:android")
include(":core:session")
include(":ui:mvi")
include(":ui:designsystem")
include(":feature:auth")
include(":feature:devices")
include(":feature:session")
include(":ui:app")
include(":app:android")
