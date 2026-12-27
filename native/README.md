# AnkiDesk · Windows and macOS

macOS (Apple Silicon) and Windows (x64 primary, ARM64 buildable) share a C++20 + Qt Quick native client architecture. Android stays Kotlin (KMP multi-module) and the server stays Go.

## Architecture

| Process | Role | Lifecycle |
| --- | --- | --- |
| `AnkiDeskAgent` | Account session, Ed25519 identity, signaling WSS, heartbeat, tray icon, child orchestration, local policy | Persistent lightweight daemon (no JVM, no QML, no WebRTC/video codecs) |
| Qt Quick UI | Fluent 2 glass desktop window: login, devices, connect code, settings, transfer & consent views | Started on demand; closing the window does not stop active remote sessions or transfers |
| Host / Viewer | Isolated WebRTC, capture/encode (Host) or decode/render (Viewer), input, clipboard | One Viewer per remote device; Host runs only when a remote session is active |
| `AnkiDeskTransfer` | Independent file transfer worker: chunking, SHA-256 verification, resume checkpoints, rate limits, reserve guard | Started on demand; exits once transfers settle |

## Device list

The small gray text next to a device shows the last four digits of its connection code (or the last four characters of its ID if no code is available). Click the pencil to set a local nickname, or save an empty field to restore the registered name. Nicknames are scoped to the signed-in account and device ID on this computer. Search matches both names and the four displayed characters. Changing the nickname does not rename the remote device or change connection targets.

## Windows: sharing panel and custom window frames

Each shared display has its own draggable panel, initially at the lower right of the work area. After five idle seconds it folds into a status strip. Click the strip to expand it; **固定** keeps it open. **暂停控制** releases held remote keys and buttons without stopping video. **文件传输** opens the transfer panel for the current peer. **停止共享** stops the entire session, including all shared displays. The tray also provides **立即停止共享**.

Folding resizes a visible window; it never minimizes it or disables the capture guard. Loss of the indicator, a changed display configuration, and explicit stop remain terminal. Menus and window chrome use a shared Win32 renderer with DWM materials where available, opaque surfaces on Windows 10 or with transparency disabled, and system colours in high contrast. Native file pickers are intentionally retained.

For unexpected disconnects, correlate the Windows profile's `host.log` (`host start utc_ms`, `host end ms`, `stage`, `reason`) with `AnkiDeskViewer` messages in macOS Console. Durations are milliseconds. A hardware error followed by `encoder software` indicates fallback, not the session end. No credentials, peer names, file paths or clipboard payloads are needed for diagnosis.

To check the Windows chrome, cross-compile this isolated test from the external workspace, then run `FluentTest.exe` on an interactive Windows desktop (not an SSH session desktop). `--render` additionally saves the test windows' own client bitmaps to the working directory. No remote session or desktop capture is used.

```sh
"$ANKIDESK_WORK_DIR/deps/cross/c++" -std=c++20 -Wall -Wextra native/tests/fluent_windows.cpp \
  -luser32 -lgdi32 -ldwmapi -lcomctl32 -ladvapi32 -o "$ANKIDESK_WORK_DIR/tmp/FluentTest.exe"
```

## macOS viewer: on-screen trackpad

During an authorized control session, tap **触控板：关** in the top toolbar to turn the whole window into a relative trackpad. Tap the handle at the top to reveal the toolbar. The viewer remembers the mode locally. Turn it off to return to absolute mouse input.

- Slide one finger to move the arrow; tap anywhere to click at the arrow. Long-press or tap with two fingers for a right click.
- Tap, then slide on the second press to drag. For longer moves, tap **拖动**, move in several strokes, then tap **松开** or tap the surface once.
- Slide two fingers to scroll remotely, pinch to zoom locally, or pan the zoomed view with three fingers.
- On displays that report only mouse events, use press-and-slide, taps, long presses and the drag button. Multitouch gestures require separate contacts. Pausing control (F8), changing modes, losing focus or disconnecting releases a held button.

## Directory Layout

- `native/agent/` — C++20 tray daemon, signaling, identity, keychain/DPAPI integration, child process management, IPC frontend bridge
- `native/session/` — Shared session protocol helpers (CPace auth, input/clipboard framing, display/video policy, wire limits)
- `native/media/` — Platform WebRTC/media workers, macOS ScreenCaptureKit/VideoToolbox/Metal, Windows DXGI/MediaFoundation/D3D11, ARM64 helpers
- `native/transfer/` — Platform file I/O, directory traversal, collision-safe publishing, 2 GiB free-space guard, resume receipts
- `native/ui/` — Qt 6 + QML frontend, native macOS/Windows file pickers, QML compilation and ARM64 preparation scripts
- `native/tests/` — Native guard scripts (`check_native.py`, `native_boundary_test.py`), C++/ObjC++ unit tests, Qt UI checks, CPace cross-language test
- `native/bench/` — Reusable packaging, signing, delivery verification, lab backend, and cross-platform helper scripts

## Build prerequisites

Run the following commands from the repository root on a dedicated Apple Silicon build machine. The source and `ANKIDESK_WORK_DIR` must be on the same external volume, separate from the home volume. The workspace needs pre-provisioned `deps/`, `qt/`, `rtc/` and `tmp/` directories. These toolchains and signing materials are not distributed in Git. On non-PR runs the hosted workflow creates an isolated APFS build volume per platform, checks the dependency digests, runs these same packaging scripts, and uploads only verified output. See `scripts/ci/desktop-package.sh`.

```sh
# Agent (lab enables AD_TEST_ORIGIN for isolated backends; preview targets release layout)
bash native/build.sh mac lab
bash native/build.sh mac preview
bash native/build.sh windows preview

# Media workers, Transfer worker, and Qt Quick UI
bash native/media/build-mac.sh all
bash native/media/build-windows.sh
bash native/transfer/build.sh
bash native/ui/build.sh
```

Notes:
- macOS minimum deployment target is defined in `native/macos-minimum.txt` and resolved via `native/macos-target.sh`.
- Windows cross-compilation uses the toolchain provisioned under `$ANKIDESK_WORK_DIR/deps/cross`.
- Windows ARM64 Qt UI build helpers live in `native/ui/build-windows-arm64.sh` and `native/ui/qt-arm64.lock.json`.

## Core Tests

```sh
# Fast guards & packaging checks
python3 -B native/tests/check_native.py
python3 -B native/tests/native_boundary_test.py
python3 -B native/tests/mac_target_test.py
python3 -B native/tests/mac_signing_test.py
python3 -B native/tests/windows_signing_test.py
python3 -B native/tests/desktop_delivery_test.py

# Full native suite (guards, C++/ObjC++ ASan/UBSan tests, CPace Go cross-check, Qt UI & lab checks)
bash native/tests/run.sh

# Go server suite
cd server && go test ./...
```

`native/tests/check_native.py` enforces that retired desktop JVM modules, Gradle tasks, and packagers stay removed and that mobile tests run against the Android target, not a desktop client.

### Synthetic video memory check (macOS)

On an interactive Apple Silicon Mac, run from the external workspace:

```sh
bash native/media/build-mac.sh video
ANKIDESK_SCREEN_SECONDS=1800 "$ANKIDESK_WORK_DIR/bin/RTCProbe" H264 grid
```

The probe sends a generated 1080p pattern between two local WebRTC peers and renders it with Metal. After a three-second warmup, it samples the process footprint every five seconds and at the end. It fails on stalled frame changes, a missing sample, or sampled growth of 384 MiB or more above baseline. The steady interval defaults to six seconds (allowed: 6–3600). The JSON report includes the baseline, sampled peak, frame counts and pass status.

This does not capture the screen or test cursor-image allocations, capture teardown, or Windows.

## Packaging

```sh
# macOS DMG / ZIP (ad-hoc by default; formal signing requires Developer ID + notarization config)
bash scripts/macos/package.sh

# Windows x64 NSIS EXE / ZIP
bash scripts/windows/package.sh
```

Installers use `AnkiDesk.app` on macOS and `Programs\AnkiDesk` on Windows. Quit any older installation before switching. Installers do not import legacy JVM profiles or credentials.
