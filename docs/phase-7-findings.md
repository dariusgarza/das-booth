# Phase 7 Findings

## Status

Phase 7 is complete in the repo.

This phase did not add new Canon camera primitives or new native input ownership. It closed the
operator-surface mismatch left behind after Phase 6 by making the browser reflect the bridge-served
mapping state honestly.

Phase 6 remains the last hardware-verified camera-input phase on the local Canon EOS M50 setup.

## What Changed

### The browser no longer claims stale `Space` and `Enter` trigger ownership

The earlier browser surface still carried Phase 4 assumptions such as:

- `Test KEY_SPACE`
- `Test KEY_ENTER`
- hidden browser `Space` and `Enter` trigger behavior
- operator hints that implied the browser owned active trigger keys

Those stale assumptions are now removed from `web-ui`.

### Active triggers now come from bridge-served mappings

The browser now treats `GET /input-mappings` as the source of truth for visible trigger state.

Current operator-facing behavior:

- show the active enabled mappings currently served by the bridge
- show each mapping's normalized input ID, mapped action summary, and source label
- provide explicit per-mapping test buttons driven by the served mapping list
- keep a free-form `Trigger input` path for narrow diagnostics

### Browser testing stays explicit

Phase 7 keeps the verified ownership split intact:

- native HID listeners remain in the app host
- Canon execution remains in `camera-bridge`
- browser-triggered diagnostics still go through `POST /input/trigger`
- the browser no longer pretends to own physical camera-trigger hotkeys

## Verification Performed

Software-level verification completed on April 7, 2026:

- `node --check web-ui/app.js` passed
- repo search confirmed stale browser `KEY_SPACE` / `KEY_ENTER` trigger paths were removed from
  `web-ui`
- local app-host runtime started successfully on `127.0.0.1:8787` with `serve --hid-input`
- `GET /health` returned `ok: true`
- `GET /camera` returned the connected local `Canon EOS M50`
- `GET /input-mappings` returned the active bridge mappings including:
  - `KEY_BACKTICK` -> `CAPTURE`
  - `KEY_EQUALS` -> `FOCUS`

These checks confirm that the browser-facing trigger source now matches the verified Phase 6
mapping state instead of the older browser-owned assumptions.

## Closeout

Phase 7 is complete as an operator cleanup phase.

The Phase 7 outcomes are:

- the browser surface is now mapping-driven instead of `Space` / `Enter` driven
- operator-visible trigger state now comes from the bridge
- manual browser trigger testing remains explicit and narrow
- the architecture split stays intact: app-host HID, bridge execution, browser diagnostics

## Next Step

The next phase should move from runtime cleanup into product UX.

The likely Phase 8 direction is:

- an actual operator-facing booth flow
- clearer ready, in-progress, and result states
- product-shaped UX on top of the already-verified `camera-bridge` runtime
