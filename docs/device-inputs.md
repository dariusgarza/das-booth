# Device Inputs

## Principle

Device handling must be device-agnostic wherever possible.

The system should normalize raw events into generic event IDs first, then map those IDs to app actions. This keeps the capture flow independent from any specific remote vendor.

## Normalization Flow

```text
Raw device event
  -> normalized input name
  -> normalized action
  -> camera-bridge execution
```

Examples:

- keyboard backtick -> `KEY_BACKTICK` -> `CAPTURE`
- keyboard equals -> `KEY_EQUALS` -> `FOCUS`
- BLE HID button 1 -> `HID_BUTTON_1` -> `FOCUS`
- Flipper Zero OK button -> `FLIPPER_OK` -> `CAPTURE`

## Mapping Contract

The current runtime stores mappings in [config/input-mappings.json](/Users/goose/Documents/Playground/das_booth/config/input-mappings.json).

The mapping file is still intentionally small, but the action payload is now structured.

Current schema:

```json
{
  "version": 2,
  "mappings": [
    {
      "id": "hid-backtick-capture",
      "input": "KEY_BACKTICK",
      "source": "hid-keyboard",
      "enabled": true,
      "action": {
        "type": "CAPTURE",
        "cameraIndex": 0,
        "outputDir": "/tmp/das-booth-captures",
        "autofocus": true,
        "allowAutofocusFailure": true,
        "discoverySeconds": 10,
        "autofocusTimeoutSeconds": 5,
        "captureTimeoutSeconds": 15
      }
    }
  ]
}
```

Field meanings:
- `id`: stable mapping identifier for logs and diagnostics
- `input`: normalized input ID produced by the host input source
- `source`: human-readable source label
- `enabled`: whether this mapping is active
- `action.type`: normalized system action
- `action.cameraIndex`: target camera index
- `action.outputDir`: host save directory for capture actions
- `action.autofocus`: whether capture should attempt autofocus first
- `action.allowAutofocusFailure`: whether `AF_NG` may still proceed to capture
- `action.discoverySeconds`: probe/watch budget before declaring the camera unavailable
- `action.autofocusTimeoutSeconds`: autofocus wait budget
- `action.captureTimeoutSeconds`: transfer wait budget for capture actions

## Supported Actions

Initial action namespace:
- `CAPTURE`
- `FOCUS`
- `COUNTDOWN_START`

`COUNTDOWN_START` is reserved in the schema but not implemented in the bridge yet.

## Current Native Input Source

The current native input source is the macOS app-host `serve` runtime with `--hid-input`.

That source currently normalizes:
- HID keyboard backtick -> `KEY_BACKTICK`
- HID keyboard equals -> `KEY_EQUALS`

This is deliberately boring:
- no browser-specific input path
- no Accessibility permission dependency
- no Flipper-specific bridge code
- proven on both the local keyboard and Flipper Zero Bluetooth HID keyboard mode before broader remote claims
