plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.compose")
    id("ankidesk.screenshot-test")
}

kotlin {
    sourceSets {
        commonMain.dependencies {
            api(libs.compose.runtime)
            api(libs.compose.foundation)
            api(libs.compose.ui)
            // Behaviour only: focus handling, keyboard navigation and accessibility. The look is drawn here.
            implementation(libs.composeunstyled.button)
            implementation(libs.composeunstyled.textField)
            implementation(libs.composeunstyled.toggleSwitch)
            implementation(libs.composeunstyled.dialog)
            implementation(libs.composeunstyled.focusRing)
        }
        named("androidHostTest") {
            dependencies {
                implementation(libs.robolectric)
                implementation(libs.compose.ui.test.manifest)
                implementation(libs.compose.ui.test.junit4)
                implementation(libs.roborazzi.core)
                implementation(libs.roborazzi.android)
            }
        }
    }
}

// Reference images are kept next to the tests and committed.
roborazzi {
    outputDir.set(layout.projectDirectory.dir("src/androidHostTest/screenshots"))
}
