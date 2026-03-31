# Phase 4 Plan

## Goal

Phase 4 closes the gap between static input mappings and a real capture trigger path.

The phase target is:

```text
host input source
  -> normalized input ID
  -> normalized action
  -> camera-bridge execution
  -> Canon EOS M50 capture
```

## Scope

Phase 4 should deliver:

- a defined normalized action schema
- one real input source wired into the app-host runtime
- mapping-driven action execution inside `camera-bridge`
- verification that the chosen input source can trigger still capture reliably on the local Canon EOS M50 setup

Phase 4 should not try to solve:

- every future input source
- browser-owned device listeners
- countdown UX
- speculative multi-camera orchestration
- unverified camera behavior that is not proven on hardware

## Chosen Input Source

The boring working input source for this phase is `stdin` keyboard input in app-host `serve` mode.

Reasoning:

- it exercises a real host input path
- it keeps action execution in the native bridge
- it avoids macOS Accessibility permission work during the first end-to-end proof
- it is easy to reproduce and verify from the terminal

Current normalized keys for this source:

- spacebar -> `KEY_SPACE`
- return -> `KEY_ENTER`

## Normalized Action Schema

Mappings live in [config/input-mappings.json](/Users/goose/Documents/Playground/das_booth/config/input-mappings.json).

Schema shape:

```json
{
  "version": 2,
  "mappings": [
    {
      "id": "stdin-space-capture",
      "input": "KEY_SPACE",
      "source": "stdin-keyboard",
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

Contract notes:

- `input` stays device-agnostic and normalized before mapping.
- `action.type` is the stable namespace boundary.
- capture-specific parameters live on the action object instead of being implied by the input source.
- unknown or reserved action types must fail explicitly instead of being guessed.

## Runtime Shape

Phase 4 execution path:

1. app host starts `serve`
2. optional `--stdin-input` loop reads terminal keypresses
3. keypress is normalized to an input ID
4. bridge loads the mapping config
5. bridge resolves enabled mappings for that input
6. bridge executes the normalized action
7. successful capture updates bridge-side last-capture state

This keeps the architecture split intact:

- input normalization happens in the host runtime
- action execution happens in `camera-bridge`
- Canon EDSDK remains native-only
- `web-ui` stays a consumer of bridge state instead of becoming camera control glue

## Reliability Rules

Phase 4 must keep the already-proven still-capture path:

- if live view is active, stop live view first
- perform normal still capture
- restart live view after capture when possible

This is the stable path already proven against the EOS M50 and should remain the default until a better path is verified on hardware.

## Verification

Phase 4 exit checks:

- `GET /input-mappings` returns the structured mapping schema
- app-host `serve --stdin-input` accepts normalized terminal keyboard input
- pressing space triggers the mapped `CAPTURE` action
- successful capture updates bridge-side last-capture state
- repeated space presses produce repeated successful captures on the local EOS M50 setup

## Expected Follow-On Work

If the stdin keyboard path holds up, the next inputs can reuse the same normalized action executor:

- browser keyboard input
- HID button listeners
- BLE remotes
- Flipper-triggered inputs

Those future sources should only add normalization code. They should not add camera-brand-specific behavior.
