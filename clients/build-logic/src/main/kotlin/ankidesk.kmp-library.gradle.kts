import com.android.build.api.dsl.KotlinMultiplatformAndroidLibraryTarget
import org.gradle.api.plugins.BasePluginExtension
import org.jetbrains.kotlin.gradle.dsl.JvmTarget
import io.github.ankidesk.buildlogic.iosTargetsEnabled

plugins {
    id("org.jetbrains.kotlin.multiplatform")
    id("com.android.kotlin.multiplatform.library")
}

extensions.configure<BasePluginExtension> {
    archivesName.set("ankidesk" + project.path.replace(':', '-'))
}

val catalog = extensions.getByType<VersionCatalogsExtension>().named("libs")

fun intVersion(alias: String): Int =
    catalog
        .findVersion(alias)
        .get()
        .requiredVersion
        .toInt()

kotlin {
    (this as ExtensionAware).extensions.configure<KotlinMultiplatformAndroidLibraryTarget>("android") {
        // ":ui:designsystem" becomes "io.github.ankidesk.ui.designsystem"
        namespace = "io.github.ankidesk" + project.path.replace(':', '.')
        compileSdk = intVersion("android-compileSdk")
        minSdk = intVersion("android-minSdk")
        compilerOptions.jvmTarget.set(JvmTarget.JVM_17)
        withHostTest {
            isIncludeAndroidResources = true
        }
    }

    if (iosTargetsEnabled()) {
        iosArm64()
        iosSimulatorArm64()
    }

    sourceSets.commonTest.dependencies {
        implementation(kotlin("test"))
    }
}
