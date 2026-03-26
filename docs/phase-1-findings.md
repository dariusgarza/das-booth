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

## Canon Control Test Outcome

Canon EOS Utility 3 successfully detected and controlled the connected EOS M50 on this Mac.

That proved:
- the camera body is supported and healthy
- the direct USB path is good
- Canon’s own macOS control stack works on this machine

## App Host Findings

Three different host shapes were tested on macOS:

### 1. CLI bridge

The plain terminal probe initializes EDSDK but usually returns an empty camera list:

```text
[diag] EdsGetCameraList: attempt N acquired camera list
[diag] EdsGetChildCount: attempt N camera list count = 0
```

### 2. Signed sandboxed app host

A properly signed macOS app bundle with `com.apple.security.device.usb` was built.

Result:
- the app launched
- `EdsInitializeSDK()` crashed inside Canon’s framework (`CMacIOManager::OpenSelf()`)

So a sandboxed app host is currently not the working path for this machine/project.

### 3. Signed non-sandbox app host

A signed macOS app bundle was then re-signed without sandbox entitlements.

Result:
- `EdsInitializeSDK()` succeeded
- the bridge detected the actual camera

Observed output:

```text
camera-bridge-app: initializing Canon EDSDK
camera-bridge-app: watching for camera for 10 second(s)
camera status: connected
detected 1 camera(s)
[diag] EdsGetCameraList: attempt 3 acquired camera list
[diag] EdsGetChildCount: attempt 3 camera list count = 1
[diag] EdsGetDeviceInfo: camera[0] Canon EOS M50 via 0
[0] Canon EOS M50 (0, subtype=1)
```

## Interpretation

The working discovery path on this machine is now clear:

- Canon EDSDK needs more than the bare CLI host used at first
- a real signed macOS app host changes discovery behavior materially
- on this setup, app sandboxing currently causes Canon SDK initialization to crash
- a signed non-sandbox macOS app host can enumerate the EOS M50 successfully

This is enough to treat Phase 1 camera enumeration as proven on the local machine.

## Bridge Improvements Added During Investigation

The bridge now includes:
- step-by-step diagnostic output
- explicit Canon error reporting
- macOS run-loop processing after SDK init
- repeated camera-list polling
- camera-added callback registration
- `--watch <seconds>` mode for reconnect testing
- a Cocoa app-host entrypoint for macOS in addition to the CLI probe

These changes are useful for Phase 2 because the app-host shape is now the most promising base for live view, autofocus, and still capture work.
