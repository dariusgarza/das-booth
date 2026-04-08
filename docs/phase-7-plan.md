# Phase 7 Plan

## Goal

Phase 7 is an operator-surface cleanup phase.

Phase 6 proved that real HID input works through the native bridge on the local EOS M50. The next
step is to make the local control surface reflect that verified runtime honestly instead of
continuing to expose stale keyboard assumptions from earlier phases.

The target is:

```text
bridge-served input mappings
  -> operator-visible trigger labels and status
  -> safe local testing controls
  -> fewer stale or misleading UI paths
```

## Scope

Phase 7 should deliver:

- a browser control surface that reflects the current verified mappings instead of hard-coded
  `KEY_SPACE` and `KEY_ENTER`
- operator-visible trigger information pulled from the bridge-served mapping config
- removal of stale browser keyboard-trigger language that now conflicts with the verified native HID
  path
- a safer local testing surface for mapped inputs

Phase 7 should not try to solve:

- arbitrary graphical trigger editing
- browser-owned physical device listeners
- new Canon camera primitives
- speculative multi-input orchestration
- a full settings system

## Problem Statement

The current runtime is ahead of the current browser surface.

Verified runtime state after Phase 6:

- backtick -> `KEY_BACKTICK` -> `CAPTURE`
- equals -> `KEY_EQUALS` -> `FOCUS`
- native HID input is verified on the local keyboard and Flipper Zero Bluetooth HID keyboard mode

But the current `web-ui` still includes stale assumptions such as:

- `Test KEY_SPACE`
- `Test KEY_ENTER`
- browser hints that say `Press Space for capture or Enter for focus`

That mismatch is now the main operator-facing quality problem.

## First Slice

The first Phase 7 implementation slice should make the browser surface honest and boring.

Concretely:

1. remove stale browser keyboard-trigger behavior tied to `Space` and `Enter`
2. replace hard-coded trigger buttons with controls driven by current bridge-served mappings
3. show operator-facing labels for the active verified trigger keys and their mapped actions
4. preserve a narrow manual `Trigger input` path for diagnostics

This keeps the bridge as the source of truth instead of duplicating trigger knowledge in the
browser.

## Browser Surface Shape

The browser surface should consume `GET /input-mappings` as the canonical trigger source.

Desired operator behavior:

- see which inputs are active right now
- see which action each input triggers
- trigger an input manually from the browser for diagnostics when needed
- avoid accidental chat-like browser keys acting as hidden trigger shortcuts

Preferred presentation:

- current active trigger list
- source label
- normalized input ID
- mapped action summary
- a per-mapping test button when appropriate

## Reliability Rules

Phase 7 should keep the already-proven Phase 6 boring path:

- native HID listeners remain in the app host
- Canon execution remains in `camera-bridge`
- browser input testing goes through `/input/trigger`
- the browser should not pretend to own or infer physical trigger state it does not actually own

Operator-facing rules:

- no hidden browser hotkeys for camera actions by default
- no stale trigger labels
- no hard-coded trigger assumptions when the bridge already serves the current mapping state

## Exit Checks

Phase 7 is ready to close when:

- the browser no longer claims `Space` and `Enter` are the active mapped keys
- the active trigger list in the browser matches the current bridge-served mappings
- browser manual trigger controls work for the currently active verified keys
- the browser still builds and continues to show camera, operation, live-view, and last-capture
  state correctly

## Expected Follow-On Work

If Phase 7 closes cleanly, the next likely product-facing step is a very small mapping-management
slice.

That later phase can decide whether the repo needs:

- read-only mapping visibility only
- a tiny local mapping editor
- or continued file-driven mappings with a clearer operator workflow

That decision should be made after the browser surface is honest, not before.
