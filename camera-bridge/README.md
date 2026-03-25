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

## Source Layout

- [src/main.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/main.cpp)
- [src/edsdk_bridge.cpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/src/edsdk_bridge.cpp)
- [include/edsdk_bridge.hpp](/Users/goose/Documents/Playground/das_booth/camera-bridge/include/edsdk_bridge.hpp)
