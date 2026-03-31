# Phase 3 Findings

## Status

Phase 3 web UI integration is now proven on the local macOS machine against a real Canon EOS M50:

- local API-backed browser control
- live view start and stop
- repeated live-view frame refresh in the browser
- autofocus from the browser UI
- still capture from the browser UI
- last-capture preview when a browser-renderable file is available
- bridge-served input mappings in the UI

This phase is functionally complete enough to build on, with the runtime quirks below documented explicitly.

## What Was Proven

### Browser-to-bridge control path

With the signed non-sandbox macOS app host serving the local API on `127.0.0.1:8787`, the dependency-free browser UI can now:

- detect bridge reachability
- report camera and live-view state
- start live view
- request refreshed live-view frames
- trigger autofocus
- trigger still capture
- display the last saved capture when the preferred saved file is browser-renderable

### Live view and frame delivery

The local API successfully served a live-view JPEG frame from the connected EOS M50 after `POST /camera/live-view/start`.

This proves:

- the browser UI can drive the live-view session through the bridge
- the bridge can download EVF frames from the camera and return them over HTTP
- the Phase 3 preview path is working end to end on real hardware

### Browser-triggered still capture

Still capture works from the browser UI and updates the bridge-side capture state exposed through:

- `POST /camera/capture`
- `GET /camera/last-capture`
- `GET /camera/last-capture/file`

Verified browser/API-served captures include:

- [/tmp/das-booth-captures/IMG_0001.JPG](/tmp/das-booth-captures/IMG_0001.JPG)
- [/tmp/das-booth-captures/IMG_0001-1.JPG](/tmp/das-booth-captures/IMG_0001-1.JPG)

### RAW+JPEG handling

On this camera configuration, a single shutter press can produce both:

- a RAW `.CR3`
- a JPEG `.JPG`

The bridge now downloads all transfer items for the same capture and prefers the browser-renderable JPEG for `savedPath` while preserving the full file list in diagnostics/API payloads.

This matters because the browser cannot inline-render `.CR3` files directly.

## Observed Runtime Behavior

### Session-open latency is still real

Phase 3 did not remove the underlying Canon session-open cost.

Observed successful timings during this phase still included slow session opens such as:

- `7627 ms`
- `7521 ms`
- `1481 ms`
- `1431 ms`

The path is usable, but it should still be treated as operationally slow rather than instant.

### Canon RAW-only preview is not a browser feature

If the preferred saved file is only a Canon RAW `.CR3`, the UI cannot show it inline in the last-capture image slot.

The current UI behavior is:

- show the saved path and result detail
- show a placeholder instead of a broken image

When the camera is set to `RAW+JPEG`, the bridge now prefers the JPEG so the slot can render normally.

### Live-view capture is more reliable as stop-capture-restart

Trying to capture inside the already-active EVF session was not reliable enough on this setup.

Observed failure mode:

- still capture command from active live view sometimes produced no transfer request
- capture timed out waiting for file transfer
- EVF resume then failed and live view became inactive

The stable Phase 3 path is now:

- stop live view
- perform the normal still-capture flow
- restart live view in a fresh session

That path was verified on the EOS M50 and should be treated as the boring working implementation for now.

### The long-running API process needs persistent EDSDK ownership

The app-host server runtime was unreliable until Canon EDSDK was kept alive for the lifetime of the API process.

Without that keepalive behavior, `serve` mode could fail to enumerate or behave inconsistently even when one-shot app-host probes succeeded.

### Browser preview requests need to stay serialized

The live-view browser path was more stable once preview-frame requests were serialized instead of overlapping on a fixed timer.

That reduces pressure on the local API and avoids avoidable churn during repeated frame refresh.

### Live preview latency is still noticeable

The current live preview is usable, but it is not low-latency.

That is acceptable for Phase 3 because the goal here was a working and honest end-to-end preview path, not final operator responsiveness.

Latency reduction should be treated as a future optimization goal rather than additional Phase 3 scope.

## Close-Out Verification

Phase 3 close-out checks were repeated against the local API and the connected EOS M50 after the final bridge fixes:

- live view start succeeded repeatedly
- capture while live view was active succeeded repeatedly
- each capture updated the preferred `savedPath` to a fresh JPEG
- live view returned to `active=true` after each capture

Observed repeated close-out captures included:

- [/tmp/das-booth-captures/IMG_0003.JPG](/tmp/das-booth-captures/IMG_0003.JPG)
- [/tmp/das-booth-captures/IMG_0004.JPG](/tmp/das-booth-captures/IMG_0004.JPG)
- [/tmp/das-booth-captures/IMG_0005.JPG](/tmp/das-booth-captures/IMG_0005.JPG)

## Interpretation

Phase 3 is now good enough to support the next round of work.

The architecture split held:

- Canon SDK access stays inside `camera-bridge`
- `web-ui` remains a thin local control surface
- input mappings stay generic and bridge-served

The remaining technical debt is narrower and now concrete:

- session open is still slow
- autofocus result events are still not dependable enough to be the sole autofocus proof
- live view is working, but its reliable still-capture path is currently stop-capture-restart rather than uninterrupted in-session capture
- the UI still depends on a browser-renderable saved file for inline last-capture preview

Those are hardening concerns, not blockers for moving into the next phase.

## Phase Exit Decision

Phase 3 can now be treated as closed on the local Canon EOS M50 setup.
