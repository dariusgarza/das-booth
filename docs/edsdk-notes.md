# EDSDK Notes

## Reality Check

Canon EDSDK is required for the Canon M50 USB control path described in this repo. The SDK is proprietary and cannot be committed here. The repo therefore ships build wiring and native bridge code, but not the SDK itself.

## Expected Local SDK Layout

This repo expects the Canon SDK to be installed under:

```text
camera-bridge/vendor/edsdk/
  include/
    EDSDK.h
    EDSDKErrors.h
    EDSDKTypes.h
  lib/
    macos/
      EDSDK.framework/
        EDSDK
    windows/
      EDSDK.lib
```

The exact native library filename varies by Canon package and platform. The build allows overrides, but this is the default repo-local convention.

## Build Variables

The `camera-bridge` CMake setup supports:

- `EDSDK_ROOT`
- `EDSDK_INCLUDE_DIR`
- `EDSDK_LIB`

Default behavior:
- `EDSDK_ROOT` defaults to `camera-bridge/vendor/edsdk`
- `EDSDK_INCLUDE_DIR` defaults to `${EDSDK_ROOT}/include`
- on macOS, `EDSDK_LIB` defaults to `${EDSDK_ROOT}/lib/macos/EDSDK.framework/EDSDK`
- on Windows, `EDSDK_LIB` defaults to `${EDSDK_ROOT}/lib/windows/EDSDK.lib`

Example:

```bash
cmake -S . -B build \
  -DEDSDK_ROOT="$PWD/camera-bridge/vendor/edsdk"
```

If the Canon package is laid out differently, override the exact paths:

```bash
cmake -S . -B build \
  -DEDSDK_INCLUDE_DIR="/absolute/path/to/CanonSDK/HeaderFiles" \
  -DEDSDK_LIB="/absolute/path/to/CanonSDK/EDSDK.framework/EDSDK"
```

## Runtime Notes

- Only one process should own the camera session. Close Canon EOS Utility or any other tether app before running the bridge.
- USB reliability matters more than app polish in this project. Start with a direct cable and no hubs until basic control works.
- On this Mac, the signed non-sandbox macOS app host is still the preferred runtime path for real hardware control.
- Phase 2 capture uses `kEdsPropID_SaveTo = kEdsSaveTo_Host` and `EdsSetCapacity(...)` before triggering the shutter.
- Phase 2 autofocus currently uses shutter half-press. Live-view autofocus remains out of scope until live view is implemented.
- If the camera rejects remote autofocus, capture now falls back to a direct shutter attempt by default. Strict autofocus-only behavior is still available for diagnostics.
- The bridge waits for `kEdsObjectEvent_DirItemRequestTransfer` before downloading the captured file to the requested host path.
- The local Canon headers expose `kEdsStateEvent_AfResult`, but they do not document body-specific success codes. The bridge logs the raw event data and treats the accepted half-press command as the minimum autofocus signal.
- Recent successful M50 captures show `EdsOpenSession(...)` taking about 9.2-9.3 seconds, so slow session open is currently expected rather than automatically treated as a hang.
- Recent successful M50 captures also showed no usable `kEdsStateEvent_AfResult` event before timeout, even though half-press AF, still capture, transfer, and save-to-disk all completed.
- The bridge now emits live diagnostics during capture so real hardware tests can show whether time is being spent in session open, AF wait, still capture, or transfer delivery.

## Verification Plan

Once the SDK is installed and the Canon M50 is connected:

1. build `camera-bridge`
2. run the macOS app-host probe and confirm the camera enumerates
3. run `camera-bridge-app capture --output-dir /tmp/das-booth-captures`
4. confirm the session opens, autofocus is attempted, and a file is saved under the requested host directory
5. review diagnostic output for any camera-specific transfer or autofocus errors
