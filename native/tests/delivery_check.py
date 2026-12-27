"""The preview gates reject lab executables and archive contamination."""
import os
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))


def reject(check):
    try:
        check()
    except ValueError:
        return
    raise RuntimeError('invalid payload accepted')


if __name__ == '__main__':
    from delivery import verify_windows, windows_bundle, validate_pe
    from rtc_pe import check_linkage
    w = Path(os.environ['ANKIDESK_WORK_DIR'])
    bin = w/'bin'
    with tempfile.TemporaryDirectory(dir=w/'tmp') as tmp:
        path = Path(tmp)/'lab.zip'
        windows_bundle(bin, path, lab=True)
        reject(lambda: verify_windows(path))
        # Verify both copies even if the two builds happen to be identical.
        # A relative source path change must never let the preview borrow a
        # lab DLL, or a lab archive pick up a separately linked preview DLL.
        with zipfile.ZipFile(path) as staged:
            assert staged.read('transfer/datachannel.dll') == (bin/'transfer/datachannel.dll').read_bytes()
        preview_archive = Path(tmp)/'preview.zip'
        windows_bundle(bin, preview_archive, lab=False)
        with zipfile.ZipFile(preview_archive) as packed:
            assert packed.read('transfer/datachannel.dll') == (w/'build/preview/datachannel.dll').read_bytes()

        # Even regenerating the manifest cannot legitimize a substituted notice.
        bad = Path(tmp)/'wrong-notice.zip'
        name = 'transfer/licenses/openh264.txt'
        with zipfile.ZipFile(path) as source, zipfile.ZipFile(bad, 'x') as changed:
            meta = json.loads(source.read('manifest.json'))
            for entry in source.namelist():
                if entry == 'manifest.json':
                    continue
                data = b'wrong license' if entry == name else source.read(entry)
                changed.writestr(entry, data)
            meta['sha256'][name] = hashlib.sha256(b'wrong license').hexdigest()
            changed.writestr('manifest.json', json.dumps(meta))
        reject(lambda: verify_windows(bad, lab=True))
        with zipfile.ZipFile(path) as archive:
            check_linkage(archive)
            for file in ('datachannel.dll', 'AnkiDeskViewer.exe', 'AnkiDeskHost.exe'):
                class Mismatch:
                    def read(self, name):
                        value = archive.read(name)
                        if name == 'transfer/'+file:
                            # Keep an unreferenced copy of the missing symbol in
                            # the file. Substring-based validation must not pass.
                            return value.replace(b'rtcRestartIce', b'rtcStaleEntry')+b'rtcRestartIce'
                        return value
                reject(lambda: check_linkage(Mismatch()))
        reject(lambda: validate_pe('AnkiDesk.exe', (bin/'AnkiDeskAgent.exe').read_bytes(), False))
        app = (w/'build/preview/AnkiDeskAgent.exe').read_bytes()
        validate_pe('AnkiDesk.exe', app, False)
        for marker in [b'mixedLabIce', b'mixed-lab-ice', b'profile/blocked-port', b'blocked-loopback', b'blocked-relay-', b'fixture-typing-commit', b'fixture-board-image',
                       b'testLoginItem', b'testUpgrade', b'view-input-commit', b'file-fixture-drop-mobile-port', b'file-fixture-drop-port', b'file-attempt ', b'testWindowsAdoption', b'fixture-review-logout', b'upgrade-fixture', b'deviceSeedBase64',
                       b'client-session.json', 'client-session.json'.encode('utf-16le')]:
            reject(lambda: validate_pe('AnkiDesk.exe', app+marker, False))
        for marker in ('登录时启动到托盘…', 'AnkiDesk Community Preview.lnk', 'TaskbarCreated'):
            key = marker.encode('utf-16le')
            reject(lambda: validate_pe('AnkiDesk.exe', app.replace(key, bytes(len(key))), False))
        host = 'transfer/AnkiDeskHost.exe'
        reject(lambda: validate_pe(host, (bin/host).read_bytes(), False))
        preview = (w/'build/preview/AnkiDeskHost.exe').read_bytes()
        validate_pe(host, preview, False)
        for text in ('选择共享的显示器', '取消', '开始共享', '确认全部共享', '选定并继续'):
            label = text.encode('utf-16le')
            reject(lambda: validate_pe(host, preview.replace(label, b'\x00'*len(label)), False))
        arm = 'transfer/AnkiDeskEncodeArm64.exe'
        arm_data = (bin/arm).read_bytes()
        validate_pe(arm, arm_data, True)
        reject(lambda: validate_pe(arm, arm_data.replace(b'+screen-2.7.0', b'+screen-0.0.0'), True))
        reject(lambda: validate_pe(arm, (bin/host).read_bytes(), True))
        reject(lambda: validate_pe(host, (bin/arm).read_bytes(), True))
        decoder = 'transfer/AnkiDeskDecodeArm64.exe'
        validate_pe(decoder,(bin/decoder).read_bytes(),True)
        native_decoder=(w/'build/preview/AnkiDeskDecodeArm64.exe').read_bytes()
        validate_pe(decoder,native_decoder,False)
        reject(lambda: validate_pe(decoder,(bin/decoder).read_bytes(),False))
        reject(lambda: validate_pe(decoder,(bin/arm).read_bytes(),True))
        reject(lambda: validate_pe(arm,native_decoder,False))
        reject(lambda: validate_pe(decoder,native_decoder+b'lab-arm64-nv12-decoder',False))
        for marker in (b'decode-flight ', b'lab decoder delay ', 'fixture-decoder-input'.encode('utf-16le'),
                       'fixture-decoder-readback'.encode('utf-16le'), 'fixture-decoder-present'.encode('utf-16le')):
            reject(lambda: validate_pe(decoder, native_decoder+marker, False))
        ui_x64, ui_arm = 'qt/AnkiDeskQt.exe', 'qt-arm64/AnkiDeskQt.exe'
        validate_pe(ui_arm, (bin/ui_arm).read_bytes(), False)
        validate_pe(ui_x64, (bin/ui_x64).read_bytes(), False)
        reject(lambda: validate_pe(ui_x64, (bin/ui_arm).read_bytes(), False))
        reject(lambda: validate_pe(ui_arm, (bin/ui_x64).read_bytes(), False))
        for marker in (b'Qt6Test.dll', b'fixture-only', b'ui-origin', b'ui-input', b'ui-step'):
            reject(lambda: validate_pe(ui_arm, (bin/ui_arm).read_bytes()+marker, False))
        probe = w/'build/ui/windows-arm64/account-arm64.exe'
        if probe.exists():
            reject(lambda: validate_pe(ui_arm, probe.read_bytes(), False))
        reject(lambda: validate_pe(ui_arm, native_decoder, False))
        route = 'qt-arm64'.encode('utf-16le')
        reject(lambda: validate_pe('AnkiDesk.exe', app.replace(route, bytes(len(route))), False))
        viewer = 'transfer/AnkiDeskViewer.exe'
        reject(lambda: validate_pe(viewer, (bin/viewer).read_bytes(), False))
        view_binary=(w/'build/preview/AnkiDeskViewer.exe').read_bytes()
        validate_pe(viewer,view_binary,False)
        for fixture in (b'display-paths ', b'display-sizes ', b'display-rates ', b'fixture-display-failure', b'display-queue-reset',b'lab decoder exit',b'lab decoder fresh','fixture-decoder-exit'.encode('utf-16le'),b'uhd-sample '):
            reject(lambda: validate_pe(viewer, view_binary + fixture, False))
        for text in ('全部屏幕 · 拼接显示', '全部屏幕 · 独立窗口', '远端屏幕'):
            label = text.encode('utf-16le')
            reject(lambda: validate_pe(viewer,view_binary.replace(label,b'\0'*len(label)),False))
        candidate = (bin.parent/'build/preview/AnkiDeskTransfer.exe').read_bytes()
        validate_pe('transfer/AnkiDeskTransfer.exe', candidate, False)
        reject(lambda: validate_pe('transfer/AnkiDeskTransfer.exe',
               (bin/'transfer/AnkiDeskTransfer.exe').read_bytes(), False))
        for sample in (b'inputProbe', b'simulate-ice-loss', b'labTurnCA', b'testWrongProof', b'test-window-state', b'displayFixture', b'test-displays', b'test-screen-input', b'screen-check', b'display-sample ', b'test-pulse-loss', b'short-signal-grace', b'view-input-fixture', 'AnkiDesk · 仅测试 /'.encode()):
            reject(lambda: validate_pe('transfer/AnkiDeskTransfer.exe', candidate+sample, False))
        with zipfile.ZipFile(path, 'a') as z:
            z.writestr('runtime/bin/java.exe', b'invalid')
        reject(lambda: verify_windows(path, lab=True))
    print('PASS: rejected a lab package, a substituted executable and a JVM payload')
