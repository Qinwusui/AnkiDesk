plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.compose")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(project(":core:domain"))
            api(project(":ui:mvi"))
            implementation(project(":ui:designsystem"))
        }
        named("androidHostTest") {
            dependencies {
                implementation(libs.robolectric)
                implementation(libs.compose.ui.test.manifest)
                implementation(libs.compose.ui.test.junit4)
            }
        }
        commonTest.dependencies {
            implementation(libs.kotlinx.coroutines.test)
        }
    }
}
