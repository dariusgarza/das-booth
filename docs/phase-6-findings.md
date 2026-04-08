# Phase 6 Findings

## Status

Phase 6 is complete on the local Canon EOS M50 setup.

This phase replaced the terminal-only `--stdin-input` path with one real macOS-native HID
listener in the app host and verified that path against both the local keyboard and Flipper Zero
Bluetooth HID keyboard mode.

## What Was Proven

### The app host now listens to real macOS HID keyboard events

The Phase 4 `stdin` loop is gone from the active runtime path.

The macOS app host now starts a native HID listener through `IOHIDManager` and normalizes selected
keyboard usages before handing them to the existing mapping executor.

Verified runtime shape:

```text
macOS HID keyboard event
  -> normalized input ID
  -> mapped normalized action
  -> camera-bridge execution
  -> Canon EOS M50 response
```

### Local keyboard capture and focus now work through the HID path

The updated app host `serve --hid-input` runtime was verified on the local EOS M50 with these
active key mappings:

- backtick -> `KEY_BACKTICK` -> `CAPTURE`
- equals -> `KEY_EQUALS` -> `FOCUS`

Verified behavior:

- backtick produced `KEY_BACKTICK`
- `KEY_BACKTICK` triggered still capture on the EOS M50
- equals produced `KEY_EQUALS`
- `KEY_EQUALS` triggered focus on the EOS M50

Verified keyboard-triggered outputs included:

- [/tmp/das-booth-captures/IMG_0001-5.JPG](/tmp/das-booth-captures/IMG_0001-5.JPG)
- [/tmp/das-booth-captures/IMG_0001-3.JPG](/tmp/das-booth-captures/IMG_0001-3.JPG)

### Flipper Zero Bluetooth HID now works through the same bridge path

The Flipper Zero was paired as a Bluetooth HID keyboard and observed by the app host as a keyboard
device.

Early probing proved that the bridge could see raw Flipper key usages such as:

- quote -> `usagePage=0x7 usage=0x34`
- backtick -> `usagePage=0x7 usage=0x35`

After switching the active capture mapping to backtick, Flipper-sent backtick events triggered real
still capture on the EOS M50 through the same HID path as the local keyboard.

Verified Flipper-triggered captures included:

- [/tmp/das-booth-captures/IMG_0001-6.JPG](/tmp/das-booth-captures/IMG_0001-6.JPG)
- [/tmp/das-booth-captures/IMG_0001-7.JPG](/tmp/das-booth-captures/IMG_0001-7.JPG)

## Implementation Added

### Shared mapped-input execution path

The bridge now routes both HTTP-triggered inputs and native HID-triggered inputs through the same
mapped-input dispatcher.

That means:

- `/input/trigger` still works through the existing mapping executor
- native HID events now use that same mapping executor instead of a separate listener-specific path
- mapped capture state and logging stay consistent across both sources

### Native input abstraction plus macOS HID backend

Phase 6 added a small native-input layer and a macOS backend based on `IOHIDManager`.

Current scope is intentionally narrow:

- keyboard-class HID devices only
- selected keyboard usages only
- unsupported usages are logged instead of guessed

### Duplicate HID repeats are suppressed

Early verification exposed a real operator problem:

- held or repeated key input could trigger extra captures after the bridge returned to idle

Phase 6 closeout tightened this path with:

- dropping native inputs while the bridge is already busy
- dropping native inputs when another native input is already queued
- a short quiet-period throttle to suppress repeated sightings of the same HID key

This was rechecked with the Flipper Zero backtick trigger and reduced the earlier duplicate-capture
behavior to a single observed capture for the final verification pass.

## Observed Runtime Behavior

### Session-open cost still dominates first-shot latency

Phase 6 changed the input path, not the underlying Canon session-open cost.

Observed successful HID-triggered runs still included both slower and faster session opens such as:

- `7509 ms`
- `7549 ms`
- `618 ms`
- `614 ms`

The new trigger path is real, but it is still bounded by Canon session-open latency.

### Autofocus result events are still not dependable enough to become the only autofocus proof

As in earlier phases:

- the camera accepted shutter half-press autofocus commands
- no useful autofocus result event always arrived before timeout
- capture and focus still completed successfully

The proven boring path remains:

- send autofocus half-press
- wait briefly for autofocus result events
- continue when the camera accepted the half-press even if explicit AF result events do not arrive

## Closeout

Phase 6 is complete.

The verified Phase 6 outcomes are:

- the app host now has a real macOS HID keyboard listener
- laptop keyboard HID input is hardware-verified on the local EOS M50
- Flipper Zero Bluetooth HID keyboard input is hardware-verified on the local EOS M50
- backtick capture is hardware-verified
- equals focus is hardware-verified
- duplicate native input repeats are suppressed enough for practical single-button use

Phase 6 intentionally did not expand into:

- browser-side physical device listeners
- dedicated Flipper-specific transport logic beyond generic HID keyboard behavior
- broader HID coverage beyond the small verified key set

## Next Step

The next phase should move back toward product behavior rather than more input plumbing.

The most likely follow-on work is:

- operator-facing cleanup around trigger configuration or status visibility
- deciding whether input mappings stay file-driven or need a small local editing surface
- only then broadening HID coverage if a real device need appears
