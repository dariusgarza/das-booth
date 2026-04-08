# Phase 6 Plan

## Goal

Phase 6 replaces terminal-scoped `--stdin-input` with one real native input source.

The target path is:

```text
macOS HID event
  -> normalized input ID
  -> normalized action
  -> camera-bridge execution
  -> Canon EOS M50 capture
```

This phase is about proving one honest physical trigger path that does not depend on terminal focus.

## Scope

Phase 6 should deliver:

- one real macOS-native input listener in the app-host `serve` runtime
- replacement of `--stdin-input` with a real host input mode
- reuse of the existing normalized mapping and action executor path
- hardware verification that the chosen native input can trigger still capture on the local Canon EOS M50 setup

Phase 6 should not try to solve:

- every future HID usage or remote class
- browser-owned hardware listeners
- vendor-specific remote integrations
- speculative multi-input orchestration
- any camera behavior that has not been verified on hardware

## Chosen Native Input Source

The boring working native input source for this phase should be a macOS HID listener built on `IOHIDManager` inside the non-sandbox app host.

Reasoning:

- it removes the terminal-focus dependency of `--stdin-input`
- it stays in the native host layer instead of pushing device work into the browser
- it can support USB or BLE remotes that appear as standard HID devices
- it avoids the Accessibility-style dependency that a global key monitor would likely introduce
- it preserves the repo's device-agnostic mapping model

Phase 6 should make claims only for the HID usages that are actually verified on the local hardware.

## Input Contract

The mapping schema should stay action-centric and mostly unchanged.

Phase 6 should keep the existing normalized input IDs where possible:

- HID keyboard space -> `KEY_SPACE`
- HID keyboard return -> `KEY_ENTER`

If the chosen remote emits consumer-control usages instead of keyboard usages, Phase 6 may add a small number of new normalized IDs, but only for events that are actually observed and tested.

The mapping file does not need a new schema version unless Phase 6 adds new fields. Replacing the listener backend alone is not enough reason to churn the schema.

## Runtime Shape

Phase 6 runtime flow should become:

1. app host starts `serve` with the real native input source enabled
2. macOS HID callbacks receive raw usage-page and usage values
3. the host input layer normalizes supported press events into stable input IDs
4. the bridge loads the existing mapping config
5. the bridge resolves enabled mappings for that input
6. the existing normalized action executor runs the mapped action
7. successful capture updates bridge-side last-capture state

The architecture split stays the same:

- device listening and normalization remain in the host runtime
- action execution remains in `camera-bridge`
- Canon EDSDK remains native-only
- `web-ui` remains an API consumer, not a device-listener owner

## Implementation Shape

The first implementation slice should introduce a small native-input abstraction rather than adding more `stdin`-style special cases to `camera_api_server.cpp`.

Concrete changes:

- replace `enable_stdin_input` with a real native-input option on `ApiServerOptions`
- add a native input listener type that emits normalized input IDs into the existing mapping executor
- implement the first backend in macOS Objective-C++ using `IOHIDManager`
- keep `POST /input/trigger` as the shared API path for browser-triggered mapped inputs
- remove `--stdin-input` from the preferred app-host runtime and docs

The first backend should stay intentionally narrow:

- trigger on press-down events only
- ignore release events
- suppress obvious auto-repeat or held-button spam
- log unsupported HID usage-page and usage pairs for diagnostics instead of guessing mappings

## Reliability Rules

Phase 6 should keep the already-proven camera rules:

- preserve the stop-live-view, capture, restart-live-view path for still capture
- keep Canon ownership and busy-state handling exactly as verified in Phase 5
- do not queue an unbounded backlog of repeated native input events while a bridge action is already running

For the input layer specifically:

- a single physical press should produce at most one mapped action
- held buttons should not silently generate repeated captures unless that behavior is explicitly verified and desired
- device disconnect or reconnect should fail honestly and recover without inventing fake device state

## Verification

Phase 6 exit checks:

- app-host `serve` starts with the new native input source enabled and without `--stdin-input`
- the bridge logs that the HID listener is active
- a verified HID input event produces the expected normalized input ID
- that input resolves the configured mapping and triggers the mapped capture action
- repeated physical presses produce repeated successful captures on the local EOS M50 setup
- the chosen HID device can be disconnected and reconnected without requiring a bridge restart, or the failure mode is documented explicitly if macOS behavior proves otherwise

## Risks And Assumptions

- the exact HID usages produced by the final remote are not yet known and must be observed before claiming support
- some remotes may emit consumer-control usages instead of keyboard usages
- the non-sandbox macOS app host remains the only honest runtime to make native-input claims in this repo
- if macOS permission or entitlement behavior turns out to matter for the chosen listener path, that should be documented before broadening the scope

## Expected Follow-On Work

If the first HID listener works, later phases can extend the same normalized action path to:

- additional HID usages
- BLE remotes that surface through the same HID stack
- device-specific adapters only when the generic HID path is proven insufficient

Those follow-on phases should add normalization coverage, not camera-brand-specific behavior.
