# Phase 5 Plan

## Goal

Phase 5 is a reliability-hardening phase.

The immediate target is to make the long-running bridge behave more honestly when Canon ownership,
busy-state, or session-state conflicts happen, without changing the boring working camera path that
was proven in earlier phases.

## Scope

Phase 5 should focus on:

- explicit bridge and API reporting for camera-busy or ownership-conflict failures
- preserving the proven stop-live-view, capture, restart-live-view path
- making failure states easier to distinguish from true disconnects
- keeping the architecture split intact between `camera-bridge` and `web-ui`

Phase 5 should not expand into:

- new browser UX flows
- speculative multi-camera orchestration
- unverified performance claims
- fake reconnect behavior that has not been proven on real hardware

## First Slice

The first implementation slice for Phase 5 is:

1. classify Canon busy and ownership-style errors as `camera_busy`
2. return those conflicts consistently through the local HTTP API
3. document Phase 5 as in progress while Phase 4 remains the last hardware-complete phase

This directly addresses the concrete runtime issue observed in Phase 4:

- a stale bridge process could still hold exclusive camera ownership
- the resulting failure was real, but the API surface did not describe it clearly enough

## Reliability Rules

Phase 5 should keep the already-proven rules unless hardware verification proves a better path:

- treat camera ownership as exclusive
- keep Canon execution in `camera-bridge`
- treat slow session open as operationally slow, not automatically hung
- continue using autofocus fallback behavior unless explicit AF result events become trustworthy on hardware

## Exit Checks

The initial Phase 5 hardening work is complete when:

- ownership or port-in-use failures surface as `camera_busy`
- `POST /camera/capture` returns a conflict instead of a generic error for those cases
- `POST /camera/focus`, `POST /camera/live-view/start`, and `POST /input/trigger` do the same
- the bridge still builds cleanly after the status-classification changes

## Verification Status

Phase 5 is complete on the local Canon EOS M50 setup.

The planned reliability-hardening slices were implemented and re-checked against the local EOS M50
where the phase made runtime claims.

## Closeout

Phase 5 closes with these verified outcomes:

- Canon ownership conflicts surface as `camera_busy`
- the local API returns `409 Conflict` for those verified conflict cases
- stale live-view sessions reset cleanly after fatal failures and can be restarted explicitly
- machine-readable `recoveryAction` hints are preserved through bridge, API, and browser surfaces
- the browser control surface now makes bridge target selection explicit and shows bridge operation state

Open issues after Phase 5 are operational rather than architectural:

- session open on the EOS M50 is still slow
- browser-side physical input listeners are still out of scope
- non-stdin native input listeners are still not implemented
