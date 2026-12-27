plugins {
    id("ankidesk.kmp-library")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(project(":core:domain"))
            implementation(project(":core:proto"))
            implementation(project(":core:crypto"))
            implementation(project(":core:data"))
            implementation(project(":core:database"))
            implementation(libs.kotlinx.coroutines.core)
            implementation(libs.ktor.client.core)
            implementation(libs.ktor.client.websockets)
            implementation(libs.okio)
        }
        jvmTest.dependencies {
            implementation(libs.ktor.client.mock)
            implementation(project(":core:session"))
            implementation(project(":host:core"))
            implementation(libs.kotlinx.coroutines.test)
            implementation(libs.ktor.client.cio)
            implementation("io.ktor:ktor-server-core:3.6.1")
            implementation("io.ktor:ktor-server-cio:3.6.1")
            implementation("io.ktor:ktor-server-websockets:3.6.1")
        }
    }
}
