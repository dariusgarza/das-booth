# Device Inputs

## Principle

Device handling must be device-agnostic wherever possible.

The system should normalize raw events into generic event IDs first, then map those IDs to app actions. This keeps the capture flow independent from any specific remote vendor.

## Normalization Flow

```text
Raw device event
  -> normalized input name
  -> action mapping
  -> bridge or UI command
```

Examples:

- keyboard spacebar -> `KEY_SPACE` -> `CAPTURE`
- BLE HID button 1 -> `HID_BUTTON_1` -> `FOCUS`
- Flipper Zero OK button -> `FLIPPER_OK` -> `CAPTURE`

## Mapping Contract

Phase 1 stores mappings in [config/input-mappings.json](/Users/goose/Documents/Playground/das_booth/config/input-mappings.json).

The mapping file is intentionally simple:
- `input` is a normalized event ID
- `action` is a high-level system action
- `source` is optional metadata for humans

## Supported Actions

Initial action namespace:
- `CAPTURE`
- `FOCUS`
- `COUNTDOWN_START`

Additional actions can be added later without changing the normalization rule.

## Phase 1 Limitation

No input listener is implemented yet. This document only locks the normalization contract so later host input code does not bake Flipper-specific logic into the bridge.
