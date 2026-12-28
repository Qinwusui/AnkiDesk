"""Focused relay checks; all compiled artifacts use a private temporary directory.

Usage: ANKIDESK_WORK_DIR=<existing native workspace> python3 -B native/tests/budget_media_check.py
Add --platform-compile for macOS syntax and Windows host/viewer object checks.
Never invokes a desktop build or regenerates shared dependencies.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--platform-compile', action='store_true')
    args = parser.parse_args()
    work = Path(os.environ['ANKIDESK_WORK_DIR'])
    root = Path(__file__).resolve().parents[2]
    rtc = work / 'deps/rtc/webrtc'
    runtime = work / 'deps/macos-arm64-14.0-v2'
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='budget-media-check-') as folder:
        out = Path(folder)

        def run(command, env=None):
            subprocess.run(list(map(str, command)), cwd=root, env=env, check=True)

        includes = ['-I' + str(work / 'deps/prefix/include'), '-I' + str(work / 'rtc/source/include')]
        for name in ('budget_media', 'budget_media_restart', 'exchange', 'adaptive_video',
                     'display_demand', 'pulse', 'ice_restart'):
            run(['clang++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                 *includes, f'native/tests/{name}_test.cpp', work / 'deps/prefix/lib/libsodium.a',
                 '-framework', 'CoreFoundation', '-o', out / name])
            run([out / name])
        run(['python3', '-B', 'native/tests/budget_media_tls.py'])
        objc = rtc / 'include/sdk/objc'
        mac = ['clang++', '-std=c++20', '-fobjc-arc', '-I' + str(work / 'deps/prefix/include'),
               '-I' + str(runtime / 'include'), '-I' + str(rtc / 'include')]
        mac += ['-I' + str(objc / part) for part in (
            'base', 'api/peerconnection', 'api/video_frame_buffer', 'components/video_codec',
            'components/renderer/metal')]
        run([*mac, '-c', 'native/tests/budget_media_mac.mm', '-o', out / 'mac.o'])
        link = ['clang++', out / 'mac.o', rtc / 'lib/libwebrtc.a', runtime / 'lib/libsodium.a',
                '-Wl,-dead_strip,-ObjC', '-lz']
        for framework in ('IOSurface', 'AppKit', 'AVFoundation', 'CoreAudio', 'CoreMedia', 'CoreVideo',
                          'CoreGraphics', 'ImageIO', 'CoreFoundation', 'VideoToolbox', 'AudioToolbox',
                          'Metal', 'MetalKit', 'QuartzCore', 'IOKit', 'SystemConfiguration', 'Security',
                          'Network', 'Accelerate', 'Foundation', 'ScreenCaptureKit', 'ApplicationServices'):
            link += ['-framework', framework]
        run([*link, '-o', out / 'mac'])
        run([out / 'mac'])
        if args.platform_compile:
            definitions = ['-DAD_PATTERN_ONLY=1', '-DAD_TEST_ORIGIN=1']
            run([*mac, *definitions, '-DAD_DESKTOP_AV1=1',
                 '-I' + str(rtc / 'include/third_party/libaom/source/libaom'),
                 '-fsyntax-only', 'native/media/desktop_mac.mm'])
            win = [work / 'deps/ziglang/zig', 'c++', '-target', 'x86_64-windows-gnu', '-std=c++20',
                   '-c', '-O0', *definitions, '-DSODIUM_STATIC', '-DCURL_STATICLIB']
            win += ['-I' + str(work / part) for part in (
                'deps/prefix/include', 'deps/libsodium-win64/include', 'deps/winprefix/include',
                'rtc/source/include', 'deps/vpx-win-prefix/include')]
            env = os.environ | {'ZIG_GLOBAL_CACHE_DIR': str(out / 'zig-global'),
                                'ZIG_LOCAL_CACHE_DIR': str(out / 'zig-local')}
            for role in ('host', 'viewer'):
                run([*win, root / f'native/media/{role}_windows.cpp', '-o', out / f'{role}.obj'], env)
    print(f'PASS focused native relay checks ({time.monotonic() - started:.1f}s)')


if __name__ == '__main__':
    main()
