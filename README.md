# photobooth-tether

```text
   ____   ___   _____      ____   ____   ____  ______ __  __
  / __ \ /   | / ___/     / __ ) / __ \ / __ \/_  __// / / /
 / / / // /| | \__ \     / __  |/ / / // / / / / /  / /_/ / 
/ /_/ // ___ |___/ /    / /_/ // /_/ // /_/ / / /  / __  /  
\____//_/  |_/____/    /_____/ \____/ \____/ /_/  /_/ /_/   
```

Minimal tethered camera control prototype for a Canon M50.

This repository is intentionally scoped as a control-system MVP, not a polished photobooth app. The hard problem is local camera control over USB through Canon EDSDK while keeping the host app flexible enough to map arbitrary external inputs to generic actions.

Current phase: `Phase 8 planning`

Phase 5 status: `complete on the local Canon EOS M50 setup`

Phase 6 status: `complete on the local Canon EOS M50 setup`

Phase 7 status: `complete in repo; browser surface now reflects bridge-served input mappings`

Last completed hardware-verified phase: `Phase 6 complete on the local Canon EOS M50 setup`

Current native bridge status:
- repository structure and constraints documentation
- EDSDK initialization and camera enumeration
- camera session open and close
- autofocus trigger before still capture
- still capture with host save-to-disk
- narrow local HTTP API for capture/status integration
- initial live-view session and frame API for Phase 3 integration
- minimal dependency-free Phase 3 browser UI in `web-ui/`
- normalized action execution in `camera-bridge`
- Phase 6 macOS HID keyboard listener in app-host `serve --hid-input`
- laptop keyboard HID trigger verified on the local EOS M50
- Flipper Zero Bluetooth HID keyboard trigger verified on the local EOS M50
- explicit `camera_busy` conflict reporting for ownership and port-in-use failures
- bridge operation-state endpoint at `GET /camera/operation`
- stale live-view session reset on fatal frame/focus/capture failures
- live-view status now exposes `inactiveReason` for reset-aware recovery state
- live-view frame HTTP errors now preserve reset-aware detail and diagnostics
- live-view status and frame failures now expose machine-readable `recoveryAction` hints
- live-view-backed focus failures now expose reset-aware `recoveryAction` hints too
- `web-ui` now consumes `recoveryAction` hints in its live preview and action detail surfaces
- `web-ui` now shows the current bridge API target and bridge operation state, and ignores stale responses after API target switches

Phase 3 hardware status on the local Canon M50:
- direct app-host capture is verified
- local API capture is verified
- browser-driven live view is verified
- browser-driven capture is verified
- last-capture preview is verified when a browser-renderable file is available
- session open is still noticeably slow on this body
- explicit `kEdsStateEvent_AfResult` events are still not dependable enough to treat as the only autofocus proof

Phase 4 hardware status on the local Canon M50:
- app-host `serve --stdin-input` sees the connected camera
- `KEY_SPACE` maps to `CAPTURE` and triggers still capture
- repeated stdin spacebar triggers produced repeated successful captures
- bridge-side `last-capture` state updated after stdin-triggered captures
- browser `Space` and `Enter` now trigger the same mapped native actions through the bridge

Phase 5 hardware status on the local Canon M50:
- ownership conflicts now surface as `camera_busy`
- the local HTTP API returns `409 Conflict` for verified busy/ownership cases
- stale live-view sessions reset cleanly after fatal frame/focus failures
- `GET /camera/live-view/frame` preserves reset-aware detail and diagnostics
- `recoveryAction` hints are verified through bridge, API, and browser
- browser recovery hints are verified for live-view session reset
- browser bridge-target switching and operation-state visibility are verified on the local control surface

Phase 6 hardware status on the local Canon M50:
- app-host `serve --hid-input` detects the internal keyboard and Flipper Zero Bluetooth HID keyboard
- backtick maps to `KEY_BACKTICK` and triggers still capture
- equals maps to `KEY_EQUALS` and triggers focus
- Flipper Zero Bluetooth HID backtick triggers still capture through the same bridge path
- duplicate native input repeats are suppressed enough for single-button use
- latest verified HID-triggered captures included `/tmp/das-booth-captures/IMG_0001-7.JPG`

Still not implemented:
- browser-side physical input listeners
- broad HID coverage beyond the small verified key set

Phase 5 intentionally did not add:
- multi-camera orchestration
- browser-side direct device listeners
- speculative reconnect behavior beyond the verified boring restart path

## Repository Layout

```text
photobooth-tether/
  README.md
  AGENTS.md
  docs/
  camera-bridge/
  web-ui/
  config/
  scripts/
```

## Architecture Summary

The target architecture is:

`Input device -> local host app -> camera-bridge -> Canon M50 over USB`

`camera-bridge` is a native C++ layer that owns Canon SDK access. `web-ui` talks to the bridge through the local API and does not link to Canon SDK directly.

## Native Quick Start

1. Install Canon EDSDK locally. The SDK is not committed to this repo.
2. Copy the SDK headers and libraries into the layout documented in [docs/edsdk-notes.md](/Users/goose/Documents/Playground/das_booth/docs/edsdk-notes.md).
3. Configure and build:

```bash
cmake -S . -B build -DEDSDK_ROOT="$PWD/camera-bridge/vendor/edsdk"
cmake --build build --target camera_bridge_cli
```

4. Run the bridge probe:

```bash
./build/camera-bridge/camera-bridge
```

5. Run a host-save capture:

```bash
./build/camera-bridge/camera-bridge capture --output-dir /tmp/das-booth-captures
```

Expected behavior:
- if the SDK loads and no camera is attached, the bridge prints `disconnected`
- if a supported Canon camera is attached over USB and available to EDSDK, the bridge prints `connected` and lists detected cameras
- if a supported Canon camera is attached and free for remote control, `capture` opens a session, attempts autofocus, and saves a still image into the requested host directory
- if the SDK is miswired, configuration or runtime fails with an explicit error

On this Mac, the signed non-sandbox macOS app host remains the preferred runtime shape when CLI discovery is unreliable.

6. Or run the local API on the app host:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app serve --port 8787 --hid-input
```

With `--hid-input` enabled:
- press backtick on a matched keyboard HID device to emit `KEY_BACKTICK`
- press `=` on a matched keyboard HID device to emit `KEY_EQUALS`
- this Phase 6 HID path is hardware-verified on the local keyboard and Flipper Zero Bluetooth HID keyboard

Current implemented API surface:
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

## Web UI Quick Start

1. Start the local bridge API:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app serve --port 8787
```

2. Open [web-ui/index.html](/Users/goose/Documents/Playground/das_booth/web-ui/index.html) in a browser.

The UI defaults to `http://127.0.0.1:8787`, polls bridge state, loads input mappings from bridge-served config, shows the active mapped inputs the bridge currently serves, and keeps browser trigger testing on explicit `/input/trigger` requests instead of browser-owned hotkeys. It can also display the last capture when the saved file is a browser-supported image format. The live preview path now fetches EVF frames through `fetch` so reset-aware JSON failures can surface operator hints such as restart or retry guidance instead of collapsing to a broken image. The browser now also shows the active bridge target and current bridge operation state so switching between local servers is explicit instead of inferred.

## Key Docs

- [Product Brief](/Users/goose/Documents/Playground/das_booth/docs/product-brief.md)
- [Architecture](/Users/goose/Documents/Playground/das_booth/docs/architecture.md)
- [Device Inputs](/Users/goose/Documents/Playground/das_booth/docs/device-inputs.md)
- [EDSDK Notes](/Users/goose/Documents/Playground/das_booth/docs/edsdk-notes.md)
- [Phase 2 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-2-findings.md)
- [Phase 3 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-3-findings.md)
- [Phase 4 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-4-findings.md)
- [Phase 5 Plan](/Users/goose/Documents/Playground/das_booth/docs/phase-5-plan.md)
- [Phase 5 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-5-findings.md)
- [Phase 6 Plan](/Users/goose/Documents/Playground/das_booth/docs/phase-6-plan.md)
- [Phase 6 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-6-findings.md)
- [Phase 7 Plan](/Users/goose/Documents/Playground/das_booth/docs/phase-7-plan.md)
- [Phase 7 Findings](/Users/goose/Documents/Playground/das_booth/docs/phase-7-findings.md)
- [Camera Bridge README](/Users/goose/Documents/Playground/das_booth/camera-bridge/README.md)

## Honest Constraints

- Canon EDSDK binaries and headers are proprietary and must be installed manually.
- The bridge code in this repo is written against common EDSDK APIs, but it is unverified in this workspace until the SDK is installed and a real camera is connected.
- Browser code is intentionally deferred because direct Canon USB control must happen in the native bridge.
