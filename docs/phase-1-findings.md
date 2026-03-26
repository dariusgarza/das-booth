# Phase 1 Findings

## Status

Phase 1 build/setup work is complete on the local macOS machine:
- Canon EDSDK `v13.20.10 for Macintosh` was integrated locally
- `camera-bridge` builds successfully against the Canon framework
- the bridge can initialize and terminate EDSDK cleanly

## What Was Proven

### Local build and SDK wiring

- `cmake` is installed and working
- Canon headers and `EDSDK.framework` are wired into `camera-bridge/vendor/edsdk`
- the native bridge binary builds successfully at:
  - [build/camera-bridge/camera-bridge](/Users/goose/Documents/Playground/das_booth/build/camera-bridge/camera-bridge)

### USB detection

With the Canon EOS M50 connected directly over USB, macOS detects the camera at the USB layer as:
- `Canon Digital Camera`
- `Canon Inc.`
- `idVendor = 1193`

This means the cable/direct connection path is good enough for OS-level USB detection.

### Canon SDK initialization

The bridge successfully executes:
- `EdsInitializeSDK()`
- `EdsSetCameraAddedHandler(...)`
- `EdsGetCameraList(...)`

## Current Blocker

Although USB detection works and EDSDK initializes, Canon EDSDK still returns an empty camera list:

```text
[diag] EdsGetCameraList: attempt N acquired camera list
[diag] EdsGetChildCount: attempt N camera list count = 0
```

This remained true across:
- direct USB connection
- camera power cycling
- camera reconnect while bridge watch mode was active
- Wi-Fi/Bluetooth disabled on the camera
- multiple run-loop delays and repeated enumeration attempts

## Interpretation

The current failure is no longer a simple repo/build/cable problem.

The remaining possibilities are:
- a camera-side state or setting still preventing EDSDK enumeration
- a Canon/macOS environment issue specific to this machine
- a difference between our minimal bridge environment and Canon’s sample app/runtime assumptions

## Recommended Next Control Test

Run a Canon-owned control path to determine whether the blocker is outside our bridge:

1. Test Canon EOS Utility on the same Mac with the same camera/cable path
2. Or install full Xcode and build Canon’s provided Swift sample app from the SDK package

Interpretation:
- if Canon’s own app/sample also fails to see the camera, the blocker is outside our bridge
- if Canon’s own app/sample works, our bridge still needs to match Canon’s runtime assumptions more closely

## Bridge Improvements Added During Investigation

The bridge now includes:
- step-by-step diagnostic output
- explicit Canon error reporting
- macOS run-loop processing after SDK init
- repeated camera-list polling
- camera-added callback registration
- `--watch <seconds>` mode for reconnect testing

These changes are useful even if the next step proves the blocker is outside the bridge.
