# photobooth-tether

Minimal tethered camera control prototype for a Canon M50.

This repository is intentionally scoped as a control-system MVP, not a polished photobooth app. The hard problem is local camera control over USB through Canon EDSDK while keeping the host app flexible enough to map arbitrary external inputs to generic actions.

Current phase: `Phase 1`

Phase 1 only delivers:
- repository structure and constraints documentation
- a native `camera-bridge` scaffold
- the smallest EDSDK path to initialize the SDK, enumerate cameras, and report connection status in the terminal

Not implemented yet:
- live view
- autofocus
- still capture
- local HTTP/WebSocket API
- browser UI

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

`camera-bridge` is a native C++ layer that owns Canon SDK access. `web-ui` is reserved for a later phase and should only talk to the bridge through a local API once capture primitives are working.

## Phase 1 Quick Start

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

Expected behavior in Phase 1:
- if the SDK loads and no camera is attached, the bridge prints `disconnected`
- if a supported Canon camera is attached over USB and available to EDSDK, the bridge prints `connected` and lists detected cameras
- if the SDK is miswired, configuration or runtime fails with an explicit error

## Key Docs

- [Product Brief](/Users/goose/Documents/Playground/das_booth/docs/product-brief.md)
- [Architecture](/Users/goose/Documents/Playground/das_booth/docs/architecture.md)
- [Device Inputs](/Users/goose/Documents/Playground/das_booth/docs/device-inputs.md)
- [EDSDK Notes](/Users/goose/Documents/Playground/das_booth/docs/edsdk-notes.md)
- [Camera Bridge README](/Users/goose/Documents/Playground/das_booth/camera-bridge/README.md)

## Honest Constraints

- Canon EDSDK binaries and headers are proprietary and must be installed manually.
- The bridge code in this repo is written against common EDSDK APIs, but it is unverified in this workspace until the SDK is installed and a real camera is connected.
- Browser code is intentionally deferred because direct Canon USB control must happen in the native bridge.
