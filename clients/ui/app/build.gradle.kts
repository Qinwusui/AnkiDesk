import org.jetbrains.kotlin.gradle.plugin.mpp.KotlinNativeTarget

plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.compose")
    id("ankidesk.serialization")
}

kotlin {
    targets.withType<KotlinNativeTarget>().configureEach {
        binaries.framework {
            baseName = "AnkiDeskApp"
            isStatic = true
        }
    }

    sourceSets {
        jvmMain.get().kotlin.srcDir("src/jvmAndroidMain/kotlin")
        androidMain.get().kotlin.srcDir("src/jvmAndroidMain/kotlin")
        if (providers.gradleProperty("ankidesk.interop").orNull == "true") {
            androidMain.get().kotlin.srcDir("src/fileInterop/kotlin")
            androidMain.get().kotlin.srcDir("src/fileTestStorage/kotlin")
            androidMain.dependencies {
                implementation(libs.ktor.client.okhttp)
            }
        }
        jvmTest.get().kotlin.srcDir("src/fileTestStorage/kotlin")
        commonMain.dependencies {
            implementation(libs.kotlinx.serialization.json)
            api(project(":ui:designsystem"))
            api(project(":core:domain"))
            api(project(":core:database"))
            api(project(":core:data"))
            implementation(project(":core:signaling"))
            implementation(project(":core:webrtc"))
            implementation(project(":core:session"))
            implementation(project(":host:core"))
            implementation(project(":feature:auth"))
            implementation(project(":feature:devices"))
            implementation(project(":feature:session"))
            implementation(libs.koin.core)
        }
        androidMain.dependencies {
            implementation(libs.androidx.activity.compose)
            implementation(project(":host:android"))
        }
        jvmTest.dependencies {
            implementation(libs.kotlinx.coroutines.test)
        }
    }
}
