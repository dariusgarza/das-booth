# Phase 2 Findings

## Status

Phase 2 camera primitives are now proven on the local macOS machine against a real Canon EOS M50:

- camera session open
- autofocus trigger
- still capture
- host save-to-disk
- narrow local HTTP API for capture/status integration

This phase is functionally complete enough to build on, with a few explicit quirks documented below.

## What Was Proven

### Direct app-host capture

The signed non-sandbox macOS app host can repeatedly:

- enumerate the EOS M50
- open a remote session
- attempt autofocus with shutter half-press
- trigger still capture
- receive `kEdsObjectEvent_DirItemRequestTransfer`
- download the captured file to the host filesystem

Verified host-saved captures include:

- [/tmp/das-booth-captures/IMG_0001-7.CR3](/tmp/das-booth-captures/IMG_0001-7.CR3)
- [/tmp/das-booth-captures/IMG_0001-9.CR3](/tmp/das-booth-captures/IMG_0001-9.CR3)

### Local API capture

The local API served from the same app host can also capture successfully:

- `POST /camera/capture`
- `GET /camera/last-capture`

Verified API-saved capture:

- [/tmp/das-booth-captures/IMG_0001-8.CR3](/tmp/das-booth-captures/IMG_0001-8.CR3)

## Observed Runtime Behavior

### Session-open latency

`EdsOpenSession(...)` is currently the slowest step in the healthy path.

Observed timings during successful captures were about:

- `9242 ms`
- `9314 ms`
- `9325 ms`

So the current bridge should be treated as "slow but working" rather than "instant".

### Autofocus behavior

Remote autofocus half-press commands are accepted by the camera, but the bridge still does not consistently receive a useful `kEdsStateEvent_AfResult` event on this body/path.

Observed successful behavior:

- shutter half-press command succeeds
- no explicit AF result event arrives before timeout
- shutter release still proceeds
- still capture and transfer complete successfully

Because of that, autofocus-failure fallback remains the default behavior in Phase 2.

### Camera state sensitivity

The capture path is sensitive to body/runtime state:

- power-cycling the camera can restore discovery after a bad state
- USB presence alone does not guarantee EDSDK enumeration
- real tests should leave the camera connected and idle for the full command

## Interpretation

Phase 2 is now good enough to support the next phase of local integration work.

The remaining technical debt is narrower than before:

- session open is slow
- AF result events are not reliable enough to use as the sole autofocus proof
- reconnect/state recovery could still be hardened further

Those are hardening concerns, not blockers for moving into minimal Phase 3 integration.
