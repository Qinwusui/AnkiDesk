plugins {
    id("ankidesk.kmp-library")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(project(":core:domain"))
            api(project(":core:webrtc"))
            implementation(project(":core:proto"))
            implementation(project(":core:crypto"))
            implementation(project(":host:core"))
            implementation(libs.kotlinx.coroutines.core)
            implementation(libs.okio)
        }
        named("androidHostTest") {
            dependencies {
                implementation(libs.kotlinx.coroutines.test)
                implementation(libs.robolectric)
            }
        }
    }
}
