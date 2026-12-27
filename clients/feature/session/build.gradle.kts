plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.compose")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            implementation(project(":core:domain"))
            implementation(project(":core:webrtc"))
            implementation(project(":host:core"))
            implementation(project(":ui:mvi"))
            implementation(project(":ui:designsystem"))
            implementation(libs.compose.runtime)
            implementation(libs.compose.foundation)
            implementation(libs.compose.ui)
        }
        named("androidHostTest") {
            dependencies {
                implementation(libs.kotlinx.coroutines.test)
                implementation(libs.robolectric)
                implementation(libs.compose.ui.test.manifest)
                implementation(libs.compose.ui.test.junit4)
            }
        }
    }
}
