# Phase 5 Findings

## Status

Phase 5 is complete on the local Canon EOS M50 setup.

The first reliability-hardening slice is now verified on the local runtime:

- Canon ownership-conflict failures now surface as `camera_busy`
- the local HTTP API now returns `409 Conflict` for those cases
- the bridge now exposes a high-level operation-state endpoint at `GET /camera/operation`
- that endpoint now proves it can report `busy` during a real in-flight bridge action

## What Was Proven

### Camera ownership conflicts now surface honestly

The concrete ownership-conflict case observed during Phase 4 was repeated on the local Canon EOS M50 setup.

Verified runtime shape:

1. one app-host server kept live view active on `127.0.0.1:8787`
2. a second app-host process attempted capture against the same camera
3. Canon returned `EDSDK error 0xC0`
4. the bridge surfaced that as `camera_busy`

Verified CLI outcome:

- `camera status: camera_busy`
- `failed to open camera session: camera is busy, already owned by another process, or Canon communication is already in use`

### HTTP conflict reporting is now hardware-verified

The same ownership-conflict case was verified through the local API on a second app-host server at `127.0.0.1:8788`.

Verified HTTP behavior:

- `POST /camera/capture` returned `409 Conflict`
- JSON payload returned `status: "camera_busy"`
- response detail preserved the underlying Canon `0xC0` conflict context

This closes the specific ambiguity called out in Phase 4 where ownership failures were real but not clearly described through the API layer.

## Implementation Added

### Busy-state classification in the native bridge

The bridge now groups Canon ownership and port-in-use style failures into the stable status `camera_busy`.

Current classified busy-style errors include:

- `EDS_ERR_DEVICE_BUSY`
- `EDS_ERR_PTP_DEVICE_BUSY`
- `EDS_ERR_COMM_PORT_IS_IN_USE`
- `EDS_ERR_SESSION_ALREADY_OPEN`

### Bridge operation-state endpoint

The local API now exposes:

- `GET /camera/operation`

Current response shape:

```json
{
  "ok": true,
  "active": false,
  "status": "idle",
  "name": "idle",
  "detail": "bridge is idle",
  "startedAtUnixMs": 0
}
```

This endpoint is intended to make bridge work observable without forcing callers to infer everything from camera disconnects or request timing.

### In-flight operation-state reporting is now verified

A timed local overlap check was run against the updated app-host server on `127.0.0.1:8788`:

1. a real `GET /camera` probe was started
2. `GET /camera/operation` was polled while that probe was still running
3. the endpoint returned repeated `busy` responses with:
   - `name: "camera_probe"`
   - `detail: "probing connected camera state"`

That verifies the operation-state endpoint is observable during real bridge work rather than only after the request completes.

## Interpretation

- the code path is in place
- the build is clean
- hardware verification is complete for `camera_busy`
- in-flight `busy` observation for `/camera/operation` is now verified

## Phase 5 Next Step

The next focused task is:

- continue Phase 5 with reconnect and stale-session recovery hardening

This means the first Phase 5 slice can now be treated as formally closed.

## Second Slice In Progress

The next implemented Phase 5 change is stale live-view session reset on fatal failures.

Current software behavior:

- fatal live-view frame, focus, or capture failures now reset the in-memory live-view session
- that prevents the bridge from continuing to advertise or reuse a session that is no longer trustworthy
- the intended boring follow-on path is a fresh `POST /camera/live-view/start`
- `GET /camera/live-view` now includes `inactiveReason` so callers can distinguish generic inactivity from later reset-specific states

Current verification status:

- this logic is implemented and the bridge still builds cleanly
- the updated status payload was verified returning `inactiveReason: "inactive"` on a fresh updated server
- a real power-cycle interruption on the local EOS M50 caused the next live-view frame request to fail and reset the stale session
- `GET /camera/live-view` then returned `inactiveReason: "session_reset"` with the fatal frame error in the detail
- a fresh `POST /camera/live-view/start` then succeeded and returned live view to `active=true`

This means the second Phase 5 slice is now hardware-verified and can be treated as closed.

## Third Slice Closed

The next operator-facing reliability gap after reconnect recovery was the live-view frame error payload.

Previous behavior:

- `GET /camera/live-view/frame` returned a generic `failed to download live view frame`
- callers could not see from the HTTP body whether the bridge had reset a stale session

Updated behavior:

- non-image live-view frame responses now return the real bridge status, detail, and diagnostics
- when a stale live-view session is reset after a fatal failure, the HTTP body now preserves that reset-aware detail

Hardware verification:

- after a real EOS M50 power-cycle interruption, `GET /camera/live-view/frame` returned HTTP `500`
- the JSON body included:
  - `status: "error"`
  - `detail: "failed to download EVF frame: EDSDK error 0x61 (live view session reset)"`
  - diagnostics showing both the Canon EVF download failure and the bridge-side stale-session reset

This third Phase 5 slice is now hardware-verified and can also be treated as closed.

## Fourth Slice Closed

The next operator-facing reliability gap was recovery guidance.

Updated behavior:

- `GET /camera/live-view` now returns a machine-readable `recoveryAction`
- normal inactive live-view status returns `recoveryAction: "start_live_view"`
- reset-driven live-view frame failures now return `recoveryAction: "restart_live_view"`
- warm-up frame responses return `recoveryAction: "retry_frame"`

Hardware verification:

- idle updated live-view status returned `recoveryAction: "start_live_view"`
- after a real EOS M50 power-cycle interruption during active live view, `GET /camera/live-view/frame` returned:
  - `status: "error"`
  - `detail: "failed to download EVF frame: EDSDK error 0x61 (live view session reset)"`
  - `recoveryAction: "restart_live_view"`

This fourth Phase 5 slice is also hardware-verified and can be treated as closed.

## Fifth Slice Closed

The next remaining gap was consistency across live-view-backed action failures.

Updated behavior:

- live-view-backed focus failures now preserve `recoveryAction`
- reset-driven focus failures now return `recoveryAction: "restart_live_view"`
- the follow-up `GET /camera/live-view` status matches that same reset-aware recovery state

Hardware verification:

- after a real EOS M50 power-cycle interruption during active live view, `POST /camera/focus` returned:
  - `status: "error"`
  - `detail: "failed to trigger autofocus: EDSDK error 0x61 (live view session reset)"`
  - `recoveryAction: "restart_live_view"`
- the following `GET /camera/live-view` returned:
  - `inactiveReason: "session_reset"`
  - `recoveryAction: "restart_live_view"`

This fifth Phase 5 slice is hardware-verified and can also be treated as closed.

## Sixth Slice Implemented

The next operator-facing gap was the browser control surface.

Previous behavior:

- the live preview used plain `<img src>` loading for `GET /camera/live-view/frame`
- JSON error payloads from frame failures were discarded by the browser image loader
- `recoveryAction` hints already existed in the bridge, but the browser mostly collapsed them into generic action failures or a broken preview

Updated behavior:

- the browser preview now fetches live-view frames explicitly and only renders the image when the response is actually an image
- JSON frame failures now preserve `detail` plus `recoveryAction` in the preview caption instead of falling back to a generic broken-image state
- the action detail surface now preserves reset-aware recovery hints for focus, capture, and mapped-input failures
- the live-view start button now switches to `Restart live view` when the bridge reports `recoveryAction: "restart_live_view"`

Verification status:

- `web-ui/app.js` now passes `node --check`
- this slice consumes API fields that were already hardware-verified in earlier Phase 5 slices
- on the updated default bridge at `127.0.0.1:8787`, after a real EOS M50 power-cycle interruption during active live view, the browser preview caption showed:
  - `failed to download EVF frame: EDSDK error 0x61 (live view session reset). Next: restart live view.`
- in that same browser repro, the primary live-view button switched from `Start live view` to `Restart live view`

This sixth Phase 5 slice is now browser- and hardware-verified and can be treated as closed.

## Seventh Slice Implemented

The next reliability gap was browser ambiguity when more than one local bridge was running.

Previous behavior:

- the browser did not clearly show which local bridge target was active after switching
- in-flight responses from the old target could still land after a switch and overwrite the page
- the browser did not expose `GET /camera/operation`, so `idle` versus `busy` still had to be inferred

Updated behavior:

- the browser now shows the current bridge API target in the connect panel and in the status facts
- switching the API target now increments a client-side epoch, cancels in-flight preview fetches, resets timers, and ignores stale responses from the old target
- the status panel now surfaces `GET /camera/operation` as a dedicated `Operation` pill plus detail text

Verification status:

- `web-ui/app.js` still passes `node --check`
- browser target switching was verified on the updated local control surface:
  - after changing the field to `http://127.0.0.1:8788` and clicking `Connect`, both browser target readouts updated to `8788`
  - the status panel reflected the new bridge target instead of silently continuing to show the old server
  - the `Operation` pill rendered the bridge operation state on the new target and showed `Idle` with detail `bridge is idle`

This seventh Phase 5 slice is now browser-verified and can be treated as closed.

## Closeout

Phase 5 is complete.

The verified Phase 5 outcomes are:

- Canon ownership and port-in-use conflicts now surface as `camera_busy`
- the local HTTP API returns `409 Conflict` for those verified conflict cases
- the bridge exposes `GET /camera/operation` and it was observed returning `busy` during real in-flight work
- stale live-view sessions now reset after fatal frame and focus failures instead of lingering in memory
- `GET /camera/live-view/frame` now preserves reset-aware detail and diagnostics over HTTP
- `recoveryAction` hints are verified through live-view status, frame failures, focus failures, and the browser control surface
- the browser now makes bridge target switching explicit and ignores stale responses after a target change

Phase 5 intentionally did not expand into:

- browser-side direct hardware input listeners
- non-stdin native input listeners
- speculative multi-camera support
- reconnect behaviors that were not proven on the local EOS M50

The remaining issues after Phase 5 are known but not blockers for closing the phase:

- session open on this EOS M50 is still noticeably slow
- autofocus result events are still not reliable enough to become the only autofocus proof
