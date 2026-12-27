plugins {
    id("ankidesk.android-app")
}

val isolatedInterop = providers.gradleProperty("ankidesk.interop").map(String::toBoolean).orElse(false)

val releaseKeystore = providers.environmentVariable("ANKIDESK_ANDROID_KEYSTORE")
val releaseKeyAlias = providers.environmentVariable("ANKIDESK_ANDROID_KEY_ALIAS")
val releaseStorePassword = credentialFile("ANKIDESK_ANDROID_STORE_PASSWORD_FILE")
val releaseKeyPassword = credentialFile("ANKIDESK_ANDROID_KEY_PASSWORD_FILE")
val releaseSigningAvailable = listOf(releaseKeystore, releaseKeyAlias, releaseStorePassword, releaseKeyPassword).all { it.isPresent }

fun credentialFile(variable: String) =
    providers.environmentVariable(variable).map { path ->
        val credential = file(path)
        check(credential.isFile) { "Missing Android release credential file for $variable" }
        credential
            .readText(
                Charsets.UTF_8,
            ).trimEnd('\r', '\n')
            .also { check(it.isNotBlank()) { "Empty Android release credential for $variable" } }
    }

android {
    namespace = "io.github.ankidesk"
    compileSdk =
        libs.versions.android.compileSdk
            .get()
            .toInt()

    defaultConfig {
        applicationId = "io.github.ankidesk"
        minSdk =
            libs.versions.android.minSdk
                .get()
                .toInt()
        targetSdk =
            libs.versions.android.targetSdk
                .get()
                .toInt()
        manifestPlaceholders["appLabel"] = "AnkiDesk"
        if (providers.gradleProperty("arm64Only").orNull == "true") {
            ndk { abiFilters += "arm64-v8a" }
        }
        versionCode = 7
        versionName = "0.1.6"
    }

    signingConfigs {
        if (releaseSigningAvailable) {
            create("release") {
                storeFile = file(releaseKeystore.get()).also { check(it.isFile) { "Android release keystore is missing" } }
                storeType = "JKS"
                storePassword = releaseStorePassword.get()
                keyAlias = releaseKeyAlias.get()
                keyPassword = releaseKeyPassword.get()
            }
        }
    }

    buildTypes.named("debug") {
        if (isolatedInterop.get()) {
            applicationIdSuffix = ".interop"
            manifestPlaceholders["appLabel"] = "AnkiDesk 测试"
        }
    }

    buildTypes.named("release") {
        isDebuggable = false
        signingConfig = signingConfigs.findByName("release")
    }

    // A different task from assembleRelease: public CI has no signing identity.
    // The resulting APK must be signed offline before it can be installed.
    buildTypes.create("candidate") {
        initWith(buildTypes.getByName("release"))
        signingConfig = null
        matchingFallbacks += "release"
    }

    if (isolatedInterop.get()) {
        sourceSets.getByName("debug") {
            kotlin.srcDir("src/interop/kotlin")
            manifest.srcFile("src/interop/AndroidManifest.xml")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        compose = true
    }
}

val requireReleaseSigning =
    tasks.register("requireReleaseSigning") {
        doLast {
            check(!isolatedInterop.get()) { "Isolated test sources cannot be packaged in release builds." }
            check(releaseSigningAvailable) {
                "Supply Android release signing environment variables."
            }
        }
    }

tasks.matching { it.name == "preCandidateBuild" }.configureEach {
    doFirst {
        check(!isolatedInterop.get() && !releaseSigningAvailable) { "Use an isolated, unsigned candidate build." }
    }
}

tasks.matching { it.name == "preReleaseBuild" || it.name == "validateSigningRelease" }.configureEach {
    dependsOn(requireReleaseSigning)
}

dependencies {
    if (isolatedInterop.get()) {
        debugImplementation(project(":core:webrtc"))
        debugImplementation(libs.kotlinx.coroutines.core)
    }
    implementation(project(":ui:app"))
    implementation(project(":host:android"))
    implementation(libs.androidx.activity.compose)
}
