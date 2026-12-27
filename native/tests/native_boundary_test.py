"""Counterexamples for the desktop retirement guard; no Gradle execution."""
from pathlib import Path
import tempfile
import unittest

from check_native import verify


class NativeBoundary(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for path in ('clients/settings.gradle.kts', 'clients/gradle/libs.versions.toml', 'native/build.sh',
                     'native/windows-resource.sh', 'native/macos-target.sh', 'native/bench/desktop_delivery.py',
                     'scripts/test-file-relay.sh', 'scripts/macos/package.sh', 'scripts/macos/upgrade.mm',
                     'scripts/windows/package.sh', 'scripts/windows/setup_guard.cpp', 'scripts/windows/setup.nsi',
                     'scripts/windows/transaction.nsh'):
            self.write(path, '')

    def write(self, path, text):
        dest = self.root/path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(text, encoding='utf-8')

    def test_preserves_android_and_host_tests(self):
        self.write('clients/settings.gradle.kts', 'include(":app:android")')
        self.write('clients/feature/session/build.gradle.kts', 'android { withHostTest {} }')
        self.write('clients/feature/session/src/androidHostTest/kotlin/UI.kt', 'import androidx.compose.ui.test.runComposeUiTest')
        self.write('clients/app/desktop/build/old.bin', '')
        verify(self.root)

    def test_rejects_even_test_only_desktop_dependencies_and_targets(self):
        for code in ('kotlin { jvm() }', 'jvm { }', 'implementation(compose.desktop.currentOs)',
                     'implementation(libs.roborazzi.compose.desktop)', 'named("jvmTest") { }'):
            with self.subTest(code=code):
                self.write('clients/feature/session/build.gradle.kts', code)
                with self.assertRaisesRegex(ValueError, 'Retired desktop Gradle task'):
                    verify(self.root)

    def test_rejects_retired_sources_even_when_not_included_in_gradle(self):
        for path in ('clients/core/data/src/jvmMain/kotlin/Store.kt', 'clients/ui/app/src/jvmTest/kotlin/Acceptance.kt',
                     'clients/core/webrtc/src/jvmAndroidMain/kotlin/Video.kt', 'spikes/probe/Test.java',
                     'clients/ui/app/src/androidHostTest/kotlin/Window.kt'):
            with self.subTest(path=path):
                self.write(path, 'import java.awt.Window' if path.endswith('Window.kt') else '')
                with self.assertRaisesRegex(ValueError, 'desktop source'):
                    verify(self.root)
                (self.root/path).unlink()

    def test_nested_desktop_task_and_workflow_are_rejected(self):
        self.write('clients/build-logic/src/main/kotlin/bad.gradle.kts', 'kotlin { jvm("desktop") }')
        with self.assertRaisesRegex(ValueError, 'Retired desktop Gradle task'):
            verify(self.root)
        (self.root/'clients/build-logic/src/main/kotlin/bad.gradle.kts').unlink()
        self.write('.github/workflows/bad.yml', 'run: ./gradlew packageReleaseDmg')
        with self.assertRaisesRegex(ValueError, 'Retired desktop packaging or launch'):
            verify(self.root)

    def test_retired_gallery_is_rejected(self):
        (self.root/'clients/app/gallery').mkdir(parents=True)
        with self.assertRaisesRegex(ValueError, 'Retired target reintroduced'):
            verify(self.root)

    def test_java_launcher_in_combined_entry_is_rejected(self):
        self.write('native/bench/desktop_delivery.py', 'command = ["java.exe", "-jar", "client.jar"]')
        with self.assertRaisesRegex(ValueError, 'Non-native desktop dependency'):
            verify(self.root)


if __name__ == '__main__':
    unittest.main()
