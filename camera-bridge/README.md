# camera-bridge

Native Canon EDSDK bridge for local tether control.

Current bridge scope:
- initialize Canon EDSDK
- enumerate connected cameras
- open and close a remote camera session
- trigger autofocus with a shutter half-press
- capture a still and save it to host disk through Canon transfer events
- start and stop a persistent EVF live-view session
- download live-view JPEG frames over the local API

Still not implemented:
- richer UI recovery flows beyond the minimal local control surface

## Build

From the repo root:

```bash
cmake -S . -B build -DEDSDK_ROOT="$PWD/camera-bridge/vendor/edsdk"
cmake --build build --target camera_bridge_cli
```

If your Canon SDK package is not in the default layout, override:

```bash
cmake -S . -B build \
  -DEDSDK_INCLUDE_DIR="/absolute/path/to/include" \
  -DEDSDK_LIB="/absolute/path/to/native/library"
```

## Run

```bash
./build/camera-bridge/camera-bridge
```

To capture and save to disk:

```bash
./build/camera-bridge/camera-bridge capture --output-dir /tmp/das-booth-captures
```

To run the local API:

```bash
./build/camera-bridge/camera-bridge serve --port 8787
```

## macOS App Host

The CLI probe is useful for diagnostics, but on this Mac the working discovery path is a signed macOS app host.

Current practical path:

1. Build `camera_bridge_app` from the repo root
2. Use the generated non-sandbox app bundle under `build/camera-bridge/`
3. Run the app-host probe, capture command, or local API from that bundle

Example build command:

```bash
cmake --build build --target camera_bridge_app
```

Example run command:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app --watch 10
```

Example capture command:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app capture --output-dir /tmp/das-booth-captures
```

Current known macOS behavior:
- CLI host: initializes EDSDK but may return zero cameras
- signed sandboxed app host: crashes inside `EdsInitializeSDK()`
- signed non-sandbox app host: successfully detects `Canon EOS M50`
- capture work should be validated on the signed non-sandbox app host first
- on macOS, the local API should be served from the non-sandbox app host for real camera control
- healthy session open is currently slow, about 9.2-9.3 seconds in recent M50 tests
- ownership or port-in-use conflicts now surface as `camera_busy` instead of a generic bridge error
- fatal live-view frame, focus, or capture failures now reset the live-view session instead of leaving stale session state in memory

## Capture Assumptions

- Host-save capture uses `kEdsPropID_SaveTo = kEdsSaveTo_Host` plus `EdsSetCapacity(...)`.
- Autofocus currently uses shutter half-press, not live-view AF.
- Capture now falls back to shutter release by default if the camera rejects remote autofocus. Use `--strict-autofocus` or `"allowAutofocusFailure": false` to make AF failure fatal again.
- The bridge waits for `kEdsObjectEvent_DirItemRequestTransfer` and downloads the delivered file directly to the requested output directory.
- Exact `kEdsStateEvent_AfResult` values are not documented in the local headers, so the bridge records the numeric event data and treats the half-press command itself as the minimum autofocus proof.
- Recent successful captures on the local M50 still did not deliver a useful `kEdsStateEvent_AfResult` before timeout, even though the half-press command and final capture succeeded.
- Live diagnostics are now emitted during `capture`, which makes it possible to see whether a slow run is blocked in session open, autofocus, still capture, or transfer delivery.

## Local API

Implemented endpoints:

- `GET /health`
- `GET /input-mappings`
- `GET /camera`
- `GET /camera/operation`
- `GET /camera/live-view`
- `POST /camera/live-view/start`
- `GET /camera/live-view/frame`
- `POST /camera/live-view/stop`
- `POST /camera/focus`
- `POST /camera/capture`
- `GET /camera/last-capture`
- `GET /camera/last-capture/file`

Default bind:

```text
http://127.0.0.1:8787
```

Example app-host server command:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app serve --port 8787 --hid-input
```

The current Phase 6 native-input scaffold listens for macOS HID keyboard events and normalizes:

- backtick -> `KEY_BACKTICK`
- `=` -> `KEY_EQUALS`

This listener path is now hardware-verified against the local EOS M50 on both the local keyboard
and Flipper Zero Bluetooth HID keyboard mode.

Example capture request:

```bash
curl -X POST http://127.0.0.1:8787/camera/capture \
  -H 'Content-Type: application/json' \
  -d '{"outputDir":"/tmp/das-booth-captures","autofocus":true}'
```

Example live-view start request:

```bash
curl -X POST http://127.0.0.1:8787/camera/live-view/start \
  -H 'Content-Type: application/json' \
  -d '{"cameraIndex":0}'
```

Example live-view frame request:

```bash
curl http://127.0.0.1:8787/camera/live-view/frame --output /tmp/das-booth-live-view.jpg
```

Example focus request:

```bash
curl -X POST http://127.0.0.1:8787/camera/focus \
  -H 'Content-Type: application/json' \
  -d '{"autofocusTimeoutSeconds":5}'
```

`GET /camera/live-view` returns the current live-view session status, including `inactiveReason` when the session is not active.
If a stale live-view session is reset after a fatal camera failure, `inactiveReason` now reports `session_reset`.
Both live-view status and live-view frame error responses now include machine-readable `recoveryAction` hints such as `start_live_view`, `restart_live_view`, or `retry_frame`.
Live-view-backed focus failures now preserve the same reset-aware recovery hints instead of collapsing to generic error text.
The current `web-ui` control surface consumes those hints and switches between retry/start/restart operator guidance instead of treating frame failures as a generic broken image.
The current `web-ui` control surface also shows the active bridge target and the bridge's current operation state so callers can tell which local server they are talking to and whether the bridge is idle or busy.
`GET /camera/operation` returns the bridge's current high-level operation state (`idle` or `busy`) so callers can distinguish camera disconnects from work already in flight.
`POST /camera/live-view/start` keeps a camera session open for preview.
`GET /camera/live-view/frame` downloads one JPEG EVF frame from the active live-view session.
When frame download fails, the JSON error body now preserves the bridge's real status/detail/diagnostics instead of collapsing to a generic message.
`POST /camera/live-view/stop` tears the live-view session down cleanly.
`POST /camera/focus` runs autofocus without triggering still capture.
`GET /input-mappings` returns the current normalized input mapping config for the Phase 3 web UI.
`POST /camera/capture`, `POST /camera/focus`, `POST /camera/live-view/start`, and `POST /input/trigger`
return HTTP `409` with status `camera_busy` when Canon reports that the camera is already busy or owned elsewhere.

Supported JSON request fields for `POST /camera/capture`:

- `outputDir`
- `cameraIndex`
- `autofocus`
- `allowAutofocusFailure`
- `discoverySeconds`
- `autofocusTimeoutSeconds`
- `captureTimeoutSeconds`

`GET /camera/last-capture` returns the last successful capture held in server memory for the current process lifetime.
`GET /camera/last-capture/file` streams the most recent saved file when it is still present on disk.

If you want strict autofocus-only behavior from the CLI or app host, use:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app capture \
  --output-dir /tmp/das-booth-captures \
  --strict-autofocus
```

## Expected Output

Possible healthy outputs:

```text
camera-bridge: initializing Canon EDSDK
camera status: disconnected
no cameras detected
```

or:

```text
camera-bridge: initializing Canon EDSDK
camera status: connected
[0] Canon EOS M50 (usb:...)
```

or from the macOS app host:

```text
camera-bridge-app: initializing Canon EDSDK
camera status: connected
detected 1 camera(s)
[0] Canon EOS M50 (0, subtype=1)
```

Capture output on success looks like:

```text
camera-bridge-app: initializing Canon EDSDK
camera-bridge-app: capturing to /tmp/das-booth-captures
[live] EdsOpenSession: opening camera session
[live] EdsOpenSession: opened camera session in 9314 ms
[live] Capture: sending still capture command
[live] kEdsObjectEvent_DirItemRequestTransfer: received transfer request for captured file
camera status: captured
captured photo to /tmp/das-booth-captures/IMG_0001.CR3
saved path: /tmp/das-booth-captures/IMG_0001.CR3
```

## Source Layout

- [src/main.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/main.cpp)
- [src/main_macos.mm](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/main_macos.mm)
- [src/edsdk_bridge.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/edsdk_bridge.cpp)
- [include/edsdk_bridge.hpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/include/edsdk_bridge.hpp)
