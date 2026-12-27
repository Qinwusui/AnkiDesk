plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.room")
}

kotlin {
    sourceSets {
        named("androidHostTest") {
            kotlin.srcDir(rootDir.resolve("core/database/src/androidHostTestFixtures/kotlin"))
            dependencies {
                implementation(libs.robolectric)
                implementation(libs.androidx.sqlite.framework)
            }
        }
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
    listOf("kspAndroid", "kspIosArm64", "kspIosSimulatorArm64")
        .filter { configurations.findByName(it) != null }
        .forEach { add(it, libs.androidx.room3.compiler) }
}
