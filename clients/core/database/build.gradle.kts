plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.room")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(project(":core:domain"))
            api(libs.androidx.room3.runtime)
            implementation(libs.androidx.sqlite.bundled)
        }
        commonTest.dependencies {
            implementation(libs.kotlinx.coroutines.test)
        }
    }
}

room3 {
    schemaDirectory("$projectDir/schemas")
}

dependencies {
    // The Room compiler runs once for every target that exists in this build.
    listOf("kspAndroid", "kspJvm", "kspIosArm64", "kspIosSimulatorArm64")
        .filter { configurations.findByName(it) != null }
        .forEach { add(it, libs.androidx.room3.compiler) }
}
