plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.compose")
}

kotlin {
    sourceSets {
        jvmMain.get().kotlin.srcDir("src/jvmAndroidMain/kotlin")
        androidMain.get().kotlin.srcDir("src/jvmAndroidMain/kotlin")
        commonMain.dependencies {
            api(project(":core:domain"))
            implementation(libs.compose.runtime)
            implementation(libs.compose.foundation)
            implementation(libs.compose.ui)
            implementation(libs.kotlinx.coroutines.core)
        }
        androidMain.dependencies {
            api(libs.webrtc.android)
        }
        jvmTest.dependencies {
            implementation(libs.kotlinx.coroutines.test)
        }
    }
}
