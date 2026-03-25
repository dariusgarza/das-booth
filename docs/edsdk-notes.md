# EDSDK Notes

## Reality Check

Canon EDSDK is required for the Canon M50 USB control path described in this repo. The SDK is proprietary and cannot be committed here. Phase 1 therefore ships build wiring and native bridge code, but not the SDK itself.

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
- Phase 1 only proves SDK load and camera enumeration. It does not prove live view or file transfer yet.

## Verification Plan

Once the SDK is installed and the Canon M50 is connected:

1. build `camera-bridge`
2. run the probe CLI
3. confirm terminal output shows `connected`
4. confirm at least one camera entry is printed with model metadata

Anything beyond that belongs to Phase 2.
