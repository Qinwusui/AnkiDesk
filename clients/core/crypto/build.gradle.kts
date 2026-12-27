plugins {
    id("ankidesk.kmp-library")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            implementation(libs.okio)
        }
    }
}
