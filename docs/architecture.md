# Architecture

## Intended System Shape

```text
Input Device
  -> Host input layer
  -> Action mapper
  -> camera-bridge
  -> Canon EDSDK
  -> Canon M50 over USB
```

Later, the `web-ui` will sit beside the input layer and talk to `camera-bridge` through a local API.

```text
                  +--------------------+
Input devices --->| Host input layer   |
                  +--------------------+
                            |
                            v
                  +--------------------+
                  | Action mapper      |
                  +--------------------+
                     |            |
                     v            v
           +----------------+   +----------------+
           | camera-bridge  |   | web-ui         |
           +----------------+   +----------------+
                     |
                     v
                Canon EDSDK
                     |
                     v
                 Canon M50
```

## Layer Responsibilities

### `camera-bridge`

Native bridge responsible for:
- initializing and terminating EDSDK
- enumerating connected cameras
- opening a camera session
- starting live view
- autofocus and capture commands
- reading and setting supported camera properties
- exposing a narrow local API for local integration

The bridge is the source of truth for camera state. UI code does not link to Canon SDK directly.

### `web-ui`

Phase 3 browser surface responsible for:
- showing bridge connection state
- preview display
- focus and capture controls
- input mapping management
- status for latest capture

### Host input layer

This sits on the host machine and converts physical device events into normalized input names. That means the mapping layer cares about events like `KEY_SPACE` or `HID_BUTTON_1`, not whether the source was a keyboard, BLE remote, or Flipper Zero.

## Why The Split Matters

- Browsers cannot directly use Canon EDSDK over USB.
- HID support differs between browser and native runtimes.
- Live preview and still capture reliability depend on owning the camera pipeline in the native layer first.

## Phase 1 Runtime

Phase 1 intentionally keeps runtime scope small:

1. start native bridge process
2. initialize EDSDK
3. enumerate connected cameras
4. print `connected` or `disconnected`
5. print discovered camera metadata when available

No persistent service is required yet.

## Local API Shape

Current implemented API:

- `GET /health`
- `GET /input-mappings`
- `GET /camera`
- `GET /camera/live-view`
- `POST /camera/live-view/start`
- `GET /camera/live-view/frame`
- `POST /camera/live-view/stop`
- `POST /camera/focus`
- `POST /camera/capture`
- `GET /camera/last-capture`
- `GET /camera/last-capture/file`

This API should stay narrow and boring, and on macOS it should run on the signed non-sandbox app-host path rather than the plain CLI host.
