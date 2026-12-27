"""Prevent silent restoration of a desktop JVM build, launcher or packager."""
from pathlib import Path
import os
import re

RETIRED = (
    'clients/app/desktop', 'clients/app/gallery', 'clients/host/desktop', 'native/ui/compose',
    'clients/build-logic/src/main/kotlin/ankidesk.desktop-app.gradle.kts',
)
FORBIDDEN_NATIVE = re.compile(
    r':(?:app|host):desktop|\bwebrtc-java\b|\bjpackage\b|\bjavaw?\.exe\b|\bJNI_CreateJavaVM\b|\.jar\b|\bclass[pP]ath\b|\bComposeUI\b',
    re.I,
)
FORBIDDEN_TASKS = re.compile(
    r':(?:app|host):desktop\b|:app:gallery\b|\bankidesk\.desktop-app\b|\bjpackage\b|'
    r'\b(?:createDistributable|createReleaseDistributable|packageDmg|packageMsi|'
    r'packageReleaseDmg|packageReleaseMsi|packageDistributionForCurrentOS)\b',
    re.I,
)
FORBIDDEN_GRADLE = re.compile(
    r'\b(?:jvm|targetFromPreset)\s*\(\s*["\']desktop["\']|\bdesktop(?:Main|Test)\b|'
    r'\bcompose\.desktop\.application\b|\bnativeDistributions\b|\bwebrtc-java\b',
    re.I,
)
DESKTOP_TEST_LIB = re.compile(r'\bcompose\s*\.\s*desktop\b|\broborazzi\s*\.\s*compose\s*\.\s*desktop\b')
DESKTOP_TEST_FILES = {
    'clients/ui/designsystem/build.gradle.kts': ('named("jvmTest")', {'compose.desktop.currentOs', 'libs.roborazzi.compose.desktop'}),
    'clients/feature/devices/build.gradle.kts': ('jvmTest.dependencies', {'compose.desktop.currentOs'}),
    'clients/feature/session/build.gradle.kts': ('jvmTest.dependencies', {'compose.desktop.currentOs'}),
}
# Deliberately limited to an ordinary jvmTest dependencies block. Do not
# suppress references elsewhere in this file or permit opt-outs by comments.
TEST_DEPENDENCY = re.compile(r'^\s*implementation\s*\(\s*(compose\.desktop\.currentOs|libs\.roborazzi\.compose\.desktop)\s*\)\s*$', re.M)
BUILD_DIRS = {'.git', '.gradle', '.kotlin', 'build', 'bin', '__pycache__'}


def walk(root):
    for parent, dirs, names in os.walk(root, followlinks=False):
        dirs[:] = [d for d in dirs if d not in BUILD_DIRS]
        yield from (Path(parent)/name for name in names)


def verify(root):
    for name in RETIRED:
        path = root/name
        if path.exists() or path.is_symlink():
            raise ValueError(f'Retired target reintroduced: {name}')

    native = root/'native'
    files = [root/'clients/settings.gradle.kts', root/'clients/gradle/libs.versions.toml',
             native/'build.sh', native/'windows-resource.sh', native/'macos-target.sh',
             native/'bench/desktop_delivery.py', root/'scripts/test-file-relay.sh',
             root/'scripts/macos/package.sh', root/'scripts/macos/upgrade.mm',
             root/'scripts/windows/package.sh']
    files.extend(root/'scripts/windows'/n for n in ('setup_guard.cpp', 'setup.nsi', 'transaction.nsh'))
    for name in ('agent', 'ui', 'transfer', 'media', 'session'):
        files.extend(walk(native/name))
    for path in files:
        if path.is_symlink() or path.suffix.lower() in {'.java', '.kt', '.jar', '.class', '.jmod'} or FORBIDDEN_NATIVE.search(path.read_text()):
            raise ValueError(f'Non-native desktop dependency: {path.relative_to(root)}')

    for path in walk(root/'clients'):
        if not (path.name.endswith('.gradle.kts') or path.suffix == '.gradle'):
            continue
        name = path.relative_to(root).as_posix()
        text = path.read_text()
        if FORBIDDEN_TASKS.search(text) or FORBIDDEN_GRADLE.search(text):
            raise ValueError(f'Retired desktop Gradle task in {name}')
        if name in DESKTOP_TEST_FILES:
            scope, allowed = DESKTOP_TEST_FILES[name]
            suffix = r'\s*\{\s*dependencies\s*\{[^{}]*\}\s*\}' if scope.startswith('named(') else r'\s*\{[^{}]*\}'
            test_block = re.compile(r'\b'+re.escape(scope)+suffix)
            text = test_block.sub(lambda block: TEST_DEPENDENCY.sub(
                lambda entry: '' if entry[1] in allowed else entry[0], block[0]), text)
        if DESKTOP_TEST_LIB.search(text):
            raise ValueError(f'Desktop Compose dependency outside isolated JVM UI tests: {name}')

    for directory in ('scripts', '.github/workflows'):
        for path in walk(root/directory):
            if path.suffix in {'.sh', '.yml', '.yaml', '.py', '.ps1', '.bat'} and FORBIDDEN_TASKS.search(path.read_text()):
                raise ValueError(f'Retired desktop packaging or launch command in {path.relative_to(root)}')


def main():
    try:
        verify(Path(__file__).resolve().parents[2])
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print('PASS desktop build, launch and packaging paths are native only; JVM test dependencies remain separate')


if __name__ == '__main__':
    main()
