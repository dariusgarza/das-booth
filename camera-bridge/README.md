# camera-bridge

Native Canon EDSDK bridge for local tether control.

Phase 1 scope is intentionally narrow:
- initialize Canon EDSDK
- enumerate connected cameras
- print connection status in the terminal

Not implemented in Phase 1:
- open session management
- live view
- autofocus
- still capture
- local HTTP or WebSocket API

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

## macOS App Host

The CLI probe is useful for diagnostics, but on this Mac the working discovery path is a signed macOS app host.

Current practical path:

1. Build `camera_bridge_app` in Xcode
2. Re-sign the built app without sandbox entitlements
3. Run the app-host probe

Example run command:

```bash
./build-xcode/camera-bridge/Debug/camera-bridge-app.app/Contents/MacOS/camera-bridge-app --watch 10
```

Current known macOS behavior:
- CLI host: initializes EDSDK but may return zero cameras
- signed sandboxed app host: crashes inside `EdsInitializeSDK()`
- signed non-sandbox app host: successfully detects `Canon EOS M50`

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

## Source Layout

- [src/main.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/main.cpp)
- [src/main_macos.mm](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/main_macos.mm)
- [src/edsdk_bridge.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/edsdk_bridge.cpp)
- [include/edsdk_bridge.hpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/include/edsdk_bridge.hpp)
