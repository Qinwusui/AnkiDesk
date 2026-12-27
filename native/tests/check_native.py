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
    r'\bjvm\s*[({]|\btargetFromPreset\b|\b(?:desktop|jvm|jvmAndroid)(?:Main|Test)\b|\bkspJvm\b|'
    r'\bcompose\s*[.:-]\s*desktop\b|\bnativeDistributions\b|\bwebrtc-java\b',
    re.I,
)
DESKTOP_CODE = re.compile(r'\b(?:java\.awt|javax\.swing|androidx\.compose\.ui\.awt|runDesktopComposeUiTest)\b')
RETIRED_SOURCES = {'jvmMain', 'jvmAndroidMain', 'jvmTest', 'desktopMain', 'desktopTest'}
BUILD_DIRS = {'.git', '.gradle', '.kotlin', 'build', 'bin', '__pycache__'}


def walk(root):
    for parent, dirs, names in os.walk(root, followlinks=False):
        dirs[:] = [d for d in dirs if d not in BUILD_DIRS]
        yield from (Path(parent)/name for name in names if name != ".DS_Store")


def verify(root):
    for name in RETIRED:
        path = root/name
        # A checkout can retain ignored output from an older build. Never accept sources or links.
        if path.is_dir() and not path.is_symlink():
            entries = list(path.iterdir())
            if entries and all(not entry.is_symlink() and entry.name in {'build', '.DS_Store'} for entry in entries):
                continue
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

    for directory in ('native', 'scripts', 'spikes'):
        for path in walk(root/directory):
            if path.suffix.lower() in {'.java', '.kt', '.jar', '.class', '.jmod'}:
                raise ValueError(f'Non-native desktop source: {path.relative_to(root)}')

    for path in walk(root/'clients'):
        if (RETIRED_SOURCES.intersection(path.relative_to(root).parts) or path.name.endswith('.jvm.kt') or
                (path.suffix in {'.java', '.kt'} and DESKTOP_CODE.search(path.read_text()))):
            raise ValueError(f'Retired desktop source in {path.relative_to(root)}')
        if not (path.name.endswith('.gradle.kts') or path.suffix == '.gradle' or path.name == 'libs.versions.toml'):
            continue
        name = path.relative_to(root).as_posix()
        text = path.read_text()
        if FORBIDDEN_TASKS.search(text) or FORBIDDEN_GRADLE.search(text):
            raise ValueError(f'Retired desktop Gradle task in {name}')

    for directory in ('scripts', '.github/workflows'):
        for path in walk(root/directory):
            if path.suffix in {'.sh', '.yml', '.yaml', '.py', '.ps1', '.bat'} and FORBIDDEN_TASKS.search(path.read_text()):
                raise ValueError(f'Retired desktop packaging or launch command in {path.relative_to(root)}')


def main():
    try:
        verify(Path(__file__).resolve().parents[2])
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print('PASS desktop build, launch and packaging paths are native only; mobile tests use the Android target')


if __name__ == '__main__':
    main()
