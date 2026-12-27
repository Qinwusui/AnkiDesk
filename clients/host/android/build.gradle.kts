plugins {
    id("ankidesk.kmp-library")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(project(":host:core"))
        }
        androidMain.dependencies {
            implementation(project(":core:webrtc"))
        }
    }
}
