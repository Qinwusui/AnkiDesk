"""Build a self-contained Apple Silicon preview, ad-hoc signed by default."""
from pathlib import Path
import argparse
import os
import plistlib
import re
import shutil
import struct
import notices
from mac_target import MINIMUM, check_bundle
from mac_signing import developer_team, sign, verify_bundle
import subprocess as sp
from delivery import QT_LIBS, QML_MODULES
from preview_release import BUILD, VERSION


def run(*args):
    return sp.run(args, check=True, stdout=sp.PIPE, text=True).stdout



def make_icon(src, dest):
    # Share the original, lossless PNGs; an ICO conversion may only use the first (16px) image.
    raw = src.read_bytes()
    reserved, kind, count = struct.unpack_from('<HHH', raw)
    if reserved or kind != 1:
        raise ValueError('Not an icon')
    tags = {16: b'icp4', 32: b'icp5', 64: b'icp6', 128: b'ic07', 256: b'ic08'}
    payload = bytearray()
    for width, height, _, _, _, _, size, start in struct.iter_unpack('<BBBBHHII', raw[6:6+count*16]):
        side = width or 256
        if side not in tags:
            continue
        image = raw[start:start+size]
        if (height != width or len(image) != size or image[:8] != b'\x89PNG\r\n\x1a\n' or
                struct.unpack_from('>II', image, 16) != (side, side)):
            raise ValueError('Invalid PNG icon')
        payload.extend(struct.pack('>4sI', tags.pop(side), size+8)+image)
    if tags:
        raise ValueError('Missing icon sizes')
    dest.write_bytes(struct.pack('>4sI', b'icns', len(payload)+8)+payload)


def make_app(out, identity=None):
    team = developer_team(identity) if identity is not None else None
    w = Path(os.environ['ANKIDESK_WORK_DIR'])
    qt = w/'qt/mac_x64'
    app = out/'AnkiDesk Community Preview.app'
    c = app/'Contents'
    exe = c/'MacOS'
    res = c/'Resources'
    libs = c/'Frameworks'
    app.mkdir(parents=True)
    exe.mkdir(parents=True)
    res.mkdir()
    libs.mkdir()
    for name, src in notices.files(w, 'mac').items():
        shutil.copy(src, res/name)
    icon = Path(__file__).resolve().parents[2]/'scripts/windows/AnkiDesk.ico'
    make_icon(icon, res/'AnkiDesk.icns')
    with (c/'Info.plist').open('wb') as f:
        plistlib.dump({'CFBundleExecutable': 'AnkiDesk', 'CFBundleIdentifier': 'io.github.ankidesk.native.preview',
                       'CFBundleName': 'AnkiDesk Community Preview', 'CFBundlePackageType': 'APPL', 'CFBundleVersion': BUILD,
                       'CFBundleIconFile': 'AnkiDesk.icns', 'CFBundleShortVersionString': VERSION, 'LSUIElement': True, 'NSHighResolutionCapable': True,
                       'NSLocalNetworkUsageDescription': 'AnkiDesk uses your local network for confirmed screen viewing and file transfers.',
                       'LSMinimumSystemVersion': MINIMUM}, f)
    main = exe/'AnkiDesk'
    ui = exe/'AnkiDeskQt'
    shutil.copy(w/'build/preview/AnkiDeskAgent', main)
    shutil.copy(w/'bin/AnkiDeskQt', ui)
    if any(marker in ui.read_bytes() for marker in (b'QtTest.framework', b'fixture-only', b'ui-origin', b'ui-input', b'ui-step')):
        raise ValueError('Do not package a test account driver')
    if any(marker in main.read_bytes() for marker in (b'renew-once-fixture', b'testUpgrade', b'view-input-commit', b'file-fixture-drop-mobile-port', b'file-fixture-drop-port', b'file-attempt ', b'testWindowsAdoption', b'fixture-review-logout', b'upgrade-fixture', b'deviceSeedBase64', b'client-session.json', b'test-dc-unit', b'dc-transport-fixture', b'route-probe', b'routeProbe', b'mixed-lab-ice', b'mixedLabIce', b'testLoginItem', b'display-sizes ', b'display-rates ', b'--lab-config', b'testWrongProof', b'test-quality-pressure', b'test-window-state', b'displayFixture', b'test-displays', b'test-screen-input', b'test-pulse-loss', b'short-signal-grace', b'inputProbe', b'labTurnCA', b'simulate-ice-loss')):
        raise ValueError('not a preview build')
    run('install_name_tool', '-rpath', str(qt/'lib'), '@executable_path/../Frameworks', ui)
    worker = exe/'AnkiDeskTransfer'
    shutil.copy(w/'build/preview/AnkiDeskTransfer', worker)
    if any(tag in worker.read_bytes() for tag in (b'labTurnCA', b'profile/route-port', b'profile/route-local', b'profile/blocked-port', b'blocked-loopback', b'blocked-relay-', b'fixture-typing-commit', b'fixture-board-image')):
        raise ValueError('Do not package lab TLS roots')
    shutil.copy(w/'deps/rtc/webrtc/NOTICE', res/'WebRTC-Notice.txt')
    sign(worker, identity)
    files = [main, ui, worker]
    for name in ('AnkiDeskViewer', 'AnkiDeskHost'):
        src = w/'build/preview'/name
        data = src.read_bytes()
        if any(tag in data for tag in (b'fixture-detail-', b'detail-frame ', b'av1-start ', b'fixture-codec-', b'fixture-encoder-', b'fixture-decoder-', b'fixture-no-codec-receipt',
                                       b'fixture-awaiting-receipt', b'codec-receipt-held', b'codec-error ', b'codec-input-', b'codec-static-keyframe')):
            raise ValueError('Never package codec fault injection or tracing')
        if any(tag in data for tag in (b'routeProbe', b'profile/route-port', b'profile/route-local', b'mixedLabIce',
                                       b'profile/blocked-port', b'blocked-loopback', b'blocked-relay-', b'fixture-typing-commit', b'fixture-board-image',
                                       b'lab-dc-displays-vt-only', b'dc-display-feedback', b'fixture-cold-budget',
                                       b'dc-display-negotiated', b'dc-display-remb')):
            raise ValueError('Never package a multi-display transport fixture or trace')
        if b'fixture-low-motion' in data or b'inputProbe' in data or b'labTurnCA' in data or b'test-pulse-loss' in data or b'short-signal-grace' in data or b'test-quality-pressure' in data or b'test-window-state' in data or b'displayFixture' in data or b'test-displays' in data or b'test-screen-input' in data or b'screen-check' in data or b'display-sample ' in data or b'display-sizes ' in data or b'display-rates ' in data or b'view-input-fixture' in data or 'AnkiDesk · 仅测试 /'.encode() in data:
            raise ValueError('Do not package synthetic input or clipboard sources')
        if run(src, '--worker-info').strip() != 'direct-capture-unattended':
            raise ValueError('Never package a test video source')
        shutil.copy(src, exe/name)
        sign(exe/name, identity)
        files.append(exe/name)
    for lib in (*QT_LIBS, 'DBus'):
        name = 'Qt'+lib
        src = qt/'lib'/(name+'.framework')/'Versions/A'
        dst = libs/(name+'.framework')
        a = dst/'Versions/A'
        a.mkdir(parents=True)
        run('lipo', src/name, '-thin', 'arm64', '-output', a/name)
        shutil.copytree(src/'Resources', a/'Resources', ignore=shutil.ignore_patterns('*.prl'))
        (dst/'Versions/Current').symlink_to('A')
        for member in (name, 'Resources'):
            (dst/member).symlink_to('Versions/Current/'+member)
        sign(dst, identity, executable=False)
        files.append(a/name)

    def plugin(src, target):
        dst = target/src.name
        target.mkdir(parents=True, exist_ok=True)
        run('lipo', src, '-thin', 'arm64', '-output', dst)
        sign(dst, identity, executable=False)
        files.append(dst)
    plugin(qt/'plugins/platforms/libqcocoa.dylib', c/'PlugIns/platforms')
    for module, library in QML_MODULES.items():
        src = qt/'qml'/module
        target = res/'qml'/module
        target.mkdir(parents=True, exist_ok=True)
        shutil.copy(src/'qmldir', target/'qmldir')
        if library:
            # Keep executable code under PlugIns and the module metadata under Resources.
            code = c/'PlugIns'
            plugin(src/('lib'+library+'.dylib'), code)
            qmldir = target/'qmldir'
            text = qmldir.read_text()
            declaration = re.compile(r'^((?:optional )?plugin '+re.escape(library)+r')$', re.M)
            updated, count = declaration.subn(lambda m: m[1]+' '+os.path.relpath(code, target), text)
            if count != 1:
                raise ValueError('unexpected QML plugin declaration: '+module)
            qmldir.write_text(updated)
    (res/'qt.conf').write_text('[Paths]\nPrefix=..\nPlugins=PlugIns\nQmlImports=Resources/qml\n')
    for f in files:
        for line in run('otool', '-L', f).splitlines()[1:]:
            dep = line.strip().split(' (compatibility')[0]
            if dep.startswith(('/usr/lib/', '/System/Library/')):
                continue
            if not dep.startswith('@rpath/') or not (libs/dep[7:]).is_file():
                raise ValueError('Unbundled library: '+dep)
        if str(w) in run('otool', '-l', f).partition('\n')[2]:
            raise ValueError('external runtime dependency: '+f.name)
    if any(x.suffix.lower() in {'.jar', '.class', '.jmod', '.jks', '.pem'} or 'libjvm' in x.name.lower() for x in app.rglob('*')):
        raise ValueError('forbidden runtime or test credential')
    sign(ui, identity)
    sign(app, identity)
    check_bundle(app)
    if team:
        verify_bundle(app, team)
    else:
        run('codesign', '--verify', '--deep', '--strict', app)
    print('Verified native app and dependencies:', app)
    return app


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('output', type=Path)
    parser.add_argument('--sign-identity')
    args = parser.parse_args()
    make_app(args.output, args.sign_identity)
