"""Strict file inventory for private lab or native preview builds; no release path."""
import argparse
from contextlib import nullcontext
import hashlib
import json
import os
import shutil
from pathlib import Path
import struct
import tempfile
import zipfile
import notices
import windows_signing
from rtc_pe import check_linkage

ARM_LOCK = Path(__file__).resolve().parents[1]/'ui/qt-arm64.lock.json'
ARM_UI = json.loads(ARM_LOCK.read_text())['runtime']
ARM_STATIC = {**ARM_UI,
              'components.json': hashlib.sha256(ARM_LOCK.read_bytes()).hexdigest(),
              'THIRD-PARTY.txt': '7783c5ce0485cc0df232c823a33d889da802b4660925ebfa26ab1e6dd35ea3ee',
              'qt.conf': hashlib.sha256(b'[Paths]\nPrefix=.\nQmlImports=qml\nPlugins=plugins\n').hexdigest()}

QT_LIBS = ('Core', 'Gui', 'Network', 'OpenGL', 'Qml', 'QmlMeta', 'QmlModels', 'QmlWorkerScript', 'Quick')
QML_MODULES = {'QML': '', 'QtQml': 'qmlplugin', 'QtQml/Models': 'modelsplugin',
               'QtQml/WorkerScript': 'workerscriptplugin', 'QtQuick': 'qtquick2plugin',
               'QtQuick/Window': 'quickwindowplugin'}


def inventory(lab):
    files = {'AnkiDeskAgent.exe' if lab else 'AnkiDesk.exe', 'qt/AnkiDeskQt.exe',
             'qt/qt.conf', 'qt/plugins/platforms/qwindows.dll'}
    files.update('qt-arm64/'+n for n in [*ARM_STATIC, 'AnkiDeskQt.exe'])
    files.update('transfer/'+n for n in ('AnkiDeskTransfer.exe', 'AnkiDeskViewer.exe', 'AnkiDeskHost.exe', 'AnkiDeskEncodeArm64.exe', 'AnkiDeskDecodeArm64.exe', 'datachannel.dll'))
    files.add('transfer/licenses/datachannel-ice.patch')
    files.update('transfer/licenses/'+n+'.txt' for n in ('libdatachannel', 'libvpx', 'libvpx-patents', 'openh264', 'openh264-source',
                 'libjuice', 'libsrtp', 'usrsctp', 'OpenSSL', 'libsodium', 'curl', 'plog', 'datachannel-source'))
    files.update('qt/Qt6'+lib+'.dll' for lib in QT_LIBS)
    files.update('qt/'+lib+'.dll' for lib in ('libc++', 'libunwind', 'opengl32sw', 'd3dcompiler_47'))
    for module, library in QML_MODULES.items():
        files.add('qt/qml/'+module+'/qmldir')
        if library:
            files.add('qt/qml/'+module+'/'+library+'.dll')
    if not lab:
        files.update('licenses/'+name for name in [*notices.TERMS, *notices.QT_BOMS])
    return files


def validate_pe(name, data, lab):
    if len(data) < 256 or data[:2] != b'MZ':
        raise ValueError('Not PE: '+name)
    pe = struct.unpack_from('<I', data, 60)[0]
    decoder = name == 'transfer/AnkiDeskDecodeArm64.exe'
    encoder = name == 'transfer/AnkiDeskEncodeArm64.exe'
    arm = decoder or encoder or name.startswith('qt-arm64/')
    machine = b'\x64\xaa' if arm else b'\x64\x86'
    if pe+96 > len(data) or data[pe:pe+6] != b'PE\0\0'+machine or data[pe+24:pe+26] != b'\x0b\x02':
        raise ValueError('Incorrect native PE32+ architecture: '+name)
    if decoder:
        if (b'lab-arm64-nv12-decoder' in data) != lab or (b'native-arm64-nv12-decoder' in data) == lab:
            raise ValueError('Incorrect ARM64 decoder variant')
    elif encoder and b'native-arm64-nv12-encoder+screen-2.7.0' not in data:
        raise ValueError('Incorrect ARM64 companion')
    if any(marker in data for marker in (b'lab-dc-reassembly-only', b'lab-dc-displays-vt-only', b'dc-phase initial-relay')):
        raise ValueError('Isolated transport probe not permitted: '+name)
    if not lab and any(marker in data for marker in (b'dc-transport-fixture', b'test-dc-unit', b'dc-display-feedback',
                                                  b'routeProbe', b'route-probe', b'profile/route-port',
                                                  b'mixedLabIce', b'mixed-lab-ice', b'profile/blocked-port', b'blocked-loopback', b'blocked-relay-', b'fixture-typing-commit', b'fixture-board-image',
                                                  b'dc-display-negotiated', b'dc-display-remb')):
        raise ValueError('Unexpected test-only transport path: '+name)
    lower = data.lower()
    if any(x in lower for x in [b'jvm.dll', b'java.exe', b'javaw.exe', b'jni_createjavavm', b'composeui.jar']):
        raise ValueError('Forbidden runtime: '+name)
    if not lab and any(tag in data for tag in (b'lab decoder ', b'fixture-decoder-',
                                               'fixture-decoder-'.encode('utf-16le'), b'decoder fault ',
                                               b'decoder quarantine', b'decode-flight ', b'decoder late reply', b'uhd-sample ')):
        raise ValueError('Unexpected synthetic decoder or timing path: '+name)
    if not lab and (b'fixture-display-failure' in data or b'display-queue-reset' in data or b'inputProbe' in data or b'labTurnCA' in data or b'simulate-ice-loss' in data or b'test-pulse-loss' in data or b'short-signal-grace' in data or b'testWrongProof' in data or b'test-quality-pressure' in data or b'test-window-state' in data or b'displayFixture' in data or b'test-displays' in data or b'test-screen-input' in data or b'screen-check' in data or b'display-sample ' in data or b'display-sizes ' in data or b'display-rates ' in data or b'display-paths ' in data or b'view-input-fixture' in data or 'AnkiDesk · 仅测试 /'.encode() in data):
        raise ValueError('Unexpected test-only input/clipboard path: '+name)
    if name == 'transfer/AnkiDeskTransfer.exe' and (b'labTurnCA' in data) != lab:
        raise ValueError('Wrong transfer TLS trust policy')
    if name == 'transfer/AnkiDeskHost.exe':
        if (b'host-lab-pattern-only' in data) != lab or (b'host-direct-capture-unattended' in data) == lab:
            raise ValueError('Wrong host variant')
    if name == 'transfer/AnkiDeskViewer.exe':
        if not lab and any(label.encode('utf-16le') not in data for label in ('全部屏幕 · 拼接显示', '全部屏幕 · 独立窗口', '远端屏幕')):
            raise ValueError('Missing remote display menu')
        if (b'view-lab-h264' in data) != lab or (b'viewer-focus-gated-h264-vp8' in data) == lab:
            raise ValueError('Wrong viewer variant')
    if name in ('qt/AnkiDeskQt.exe', 'qt-arm64/AnkiDeskQt.exe'):
        if (b'qt6quick.dll' not in lower or b'qt-runtime %s %s %s' not in lower or
                any(x in lower for x in (b'qt6test.dll', b'fixture-only', b'ui-origin', b'ui-input', b'ui-step'))):
            raise ValueError('Not the Qt application: '+name)
    if '/' not in name:
        if 'qt-arm64'.encode('utf-16le') not in data:
            raise ValueError('Missing native ARM64 UI routing')
        if (b'--lab-config' in data) != lab or (not lab and struct.unpack_from('<H', data, pe+24+68)[0] != 2):
            raise ValueError('Wrong Agent variant')
        if not lab and any(marker in data for marker in (b'testUpgrade', b'view-input-commit', b'file-fixture-drop-mobile-port', b'file-fixture-drop-port', b'file-attempt ', b'testWindowsAdoption', b'fixture-review-logout', b'upgrade-fixture', b'deviceSeedBase64',
                                                        b'client-session.json', 'client-session.json'.encode('utf-16le'))):
            raise ValueError('Preview must not read the source installation')
        if not lab and (b'testLoginItem' in data or b'--login-item' not in data or
                        any(text.encode('utf-16le') not in data for text in
                            ('登录时启动到托盘…', 'AnkiDesk Community Preview.lnk', 'TaskbarCreated'))):
            raise ValueError('Incorrect local login settings or tray integration')
        if b'qt6core.dll' in lower:
            raise ValueError('Qt loaded in Agent')


def verify_windows(path, lab=False):
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        expected = inventory(lab)
        if set(names) != expected | {'manifest.json'} or len(names) != len(expected)+1:
            raise ValueError('Unexpected, duplicate or missing files')
        meta = json.loads(archive.read('manifest.json'))
        if meta.get('frontends') != ['x64', 'arm64'] or meta['variant'] != ('lab' if lab else 'preview') or set(meta['sha256']) != expected:
            raise ValueError('Manifest mismatch')
        for name in expected:
            info = archive.getinfo(name)
            if (info.external_attr >> 16) & 0o170000 == 0o120000 or info.file_size > 64*1024*1024:
                raise ValueError('Unsafe archive entry')
            data = archive.read(name)
            if not data or hashlib.sha256(data).hexdigest() != meta['sha256'][name]:
                raise ValueError('Corrupt file: '+name)
            if name.startswith('qt-arm64/') and name != 'qt-arm64/AnkiDeskQt.exe':
                if hashlib.sha256(data).hexdigest() != ARM_STATIC[name.split('/',1)[1]]:
                    raise ValueError('ARM64 Qt runtime mismatch: '+name)
            if name.endswith(('.dll', '.exe')):
                validate_pe(name, data, lab)
        check_linkage(archive)
        if hashlib.sha256(archive.read('transfer/licenses/openh264.txt')).hexdigest() != (
                'dd5c1c9668512530fa5a96e4c29ac4033d70a7eeb0eed7a42fddb6dd794ebdbb'):
            raise ValueError('Wrong OpenH264 license')
        for name in ('datachannel-ice.patch', 'datachannel-source.txt', 'openh264-source.txt'):
            if archive.read('transfer/licenses/'+name) != (Path(__file__).resolve().parents[1]/'media'/name).read_bytes():
                raise ValueError('Missing or different media source information')
        if archive.read('qt/qt.conf').splitlines() != [b'[Paths]', b'Prefix=.']:
            raise ValueError('Unexpected Qt search path')


def application_images():
    return {name for name in inventory(False) if name.endswith('.exe')} | {'transfer/datachannel.dll'}


def windows_bundle(bin_dir, dest, lab=False, *, signer=None):
    if signer is not None and lab:
        raise ValueError('distribution signing requires a preview payload')
    variant = 'lab' if lab else 'preview'
    agent = bin_dir/'AnkiDeskAgent.exe' if lab else bin_dir.parent/'build/preview/AnkiDeskAgent.exe'
    meta = {'variant': variant, 'platform': 'windows-x86_64', 'frontends': ['x64', 'arm64'], 'sha256': {}}
    extra = {} if lab else notices.files(bin_dir.parent, 'windows')
    mode = 'w' if lab else 'x'
    sign_images = application_images() if signer is not None else set()
    with (tempfile.TemporaryDirectory(dir=dest.parent) if signer is not None else nullcontext()) as stage, \
         zipfile.ZipFile(dest, mode, compression=zipfile.ZIP_DEFLATED, compresslevel=5) as out:
        for name in sorted(inventory(lab)):
            src = bin_dir/name if '/' in name else agent
            if not lab and Path(name).parent == Path('transfer') and name.endswith(('.exe', '.dll')):
                src = agent.parent/Path(name).name
            if name.startswith('licenses/'):
                src = extra[Path(name).name]
            if not src.is_file() or src.is_symlink():
                raise ValueError('Missing file: '+name)
            if name in sign_images:
                image = Path(stage)/name
                image.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, image)
                windows_signing.sign(signer, image)
                src = image
            content = src.read_bytes()
            meta['sha256'][name] = hashlib.sha256(content).hexdigest()
            out.writestr(name, content)
        out.writestr('manifest.json', json.dumps(meta, indent=2)+'\n')
    verify_windows(dest, lab)
    print(f'Verified {variant} x64 native archive: {dest.name} ({len(meta["sha256"])} files + manifest)')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('path', type=Path)
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    if args.verify:
        verify_windows(args.path)
    else:
        windows_bundle(Path(os.environ['ANKIDESK_WORK_DIR'])/'bin', args.path, signer=windows_signing.command())
