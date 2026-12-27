plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.serialization")
}

// Generate into build/ only. Do not put private service addresses in source control.
val endpointHost = providers.environmentVariable("ANKIDESK_BUILD_HOST")
val endpointPort = providers.environmentVariable("ANKIDESK_BUILD_PORT").orElse(if (endpointHost.isPresent) "443" else "8443")
val endpointSource = layout.buildDirectory.dir("generated/endpoint/commonMain")
val generateEndpoint = tasks.register("generateEndpoint") {
    val host = endpointHost.orElse(if (providers.environmentVariable("ANKIDESK_BUILD_PORT").isPresent) "" else "example.invalid")
    val port = endpointPort
    val output = endpointSource.map { it.file("Endpoint.kt") }
    inputs.property("host", host)
    inputs.property("port", port)
    outputs.file(output)
    doLast {
        val domain = host.get()
        val number = port.get()
        val label = Regex("[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?")
        require(domain.length <= 253 && '.' in domain && domain.split('.').all(label::matches)) { "Invalid build host" }
        require(number.matches(Regex("[1-9][0-9]{0,4}")) && number.toInt() <= 65535) { "Invalid build port" }
        output.get().asFile.apply {
            parentFile.mkdirs()
            writeText("package io.github.ankidesk.data\n\nconst val DEFAULT_SERVER_URL = \"https://$domain:$number\"\n")
        }
    }
}

kotlin {
    sourceSets {
        commonMain.get().kotlin.srcDir(generateEndpoint.map { endpointSource.get() })
        named("androidHostTest") {
            kotlin.srcDir(rootDir.resolve("core/database/src/androidHostTestFixtures/kotlin"))
            dependencies {
                implementation(libs.robolectric)
                implementation(libs.androidx.sqlite.framework)
            }
        }
        commonMain.dependencies {
            api(project(":core:domain"))
            api(project(":core:crypto"))
            api(project(":core:database"))
            implementation(libs.kotlinx.serialization.json)
            implementation(libs.ktor.client.core)
            implementation(libs.ktor.client.content.negotiation)
            implementation(libs.ktor.client.websockets)
            implementation(libs.ktor.serialization.kotlinx.json)
        }
        androidMain.dependencies {
            implementation(libs.ktor.client.okhttp)
        }
        iosMain.dependencies {
            implementation(libs.ktor.client.darwin)
        }
        commonTest.dependencies {
            implementation(libs.kotlinx.coroutines.test)
            implementation(libs.ktor.client.mock)
        }
    }
}
