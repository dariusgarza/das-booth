# Product Brief

## Goal

Build a minimal local tether prototype for a Canon M50 that proves the host computer can:
- connect to the camera over USB
- own the live preview path through Canon EDSDK
- trigger focus and still capture reliably
- accept arbitrary external device input and map it to camera actions

This is a control-system MVP, not a finished photobooth product.

## Success Criteria

The project is successful when it can:
1. Connect a Canon M50 over USB
2. Start a clean live preview with no camera UI overlays
3. Trigger autofocus
4. Capture a still image and save it locally
5. Fire the shutter from across the room through a mapped remote input

## Non-Negotiable Requirements

### Remote trigger support

The system must support third-party remote triggering through the host machine, including:
- keyboards
- Bluetooth remotes that appear as HID
- Flipper Zero acting as BLE HID or USB HID
- other programmable HID-like devices

### Device-agnostic input mapping

Raw device input must normalize into generic event names before becoming app actions.

Examples of normalized input names:
- `KEY_SPACE`
- `HID_BUTTON_1`
- `FLIPPER_OK`

Examples of actions:
- `CAPTURE`
- `FOCUS`
- `COUNTDOWN_START`

### Basic tether controls

If EDSDK exposes them cleanly, validate support for:
- shutter speed
- aperture
- white balance
- zoom, if available on the body/lens combination

These are validation features, not the primary interface.

## Phase Breakdown

### Phase 1

Deliver:
- repo scaffold
- initial docs
- native `camera-bridge` scaffold
- minimal EDSDK path for init and camera enumeration

Do not deliver:
- frontend UI
- live preview
- autofocus
- still capture

### Phase 2

Extend `camera-bridge` to support:
- live view
- autofocus
- still capture
- local file save
- tiny local API for later UI integration

### Phase 3

Add a minimal `web-ui` that can:
- show connection state
- show preview or preview placeholder
- send focus and capture commands
- load input mappings from config
- show last capture output

## Out of Scope

Do not spend time on:
- printing
- cloud upload
- sharing flows
- AI transforms
- branding
- animation polish
- multi-camera support
