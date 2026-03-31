# Phase 4 Findings

## Status

Phase 4 is complete on the local Canon EOS M50 setup.

This phase proved that normalized input mappings are now a real runtime path rather than only a documented contract.

## What Was Proven

### Normalized action execution is real

The bridge now loads structured input mappings from [config/input-mappings.json](/Users/goose/Documents/Playground/das_booth/config/input-mappings.json) and executes mapped actions in native code.

That means the runtime path is now:

```text
physical or host input
  -> normalized input ID
  -> mapped normalized action
  -> camera-bridge execution
  -> Canon EOS M50 response
```

### One native input source works end to end

The macOS app-host `serve --stdin-input` path was verified against the real EOS M50.

Verified behavior:

- terminal spacebar normalized to `KEY_SPACE`
- `KEY_SPACE` mapped to `CAPTURE`
- repeated terminal triggers produced repeated successful captures
- bridge-side last-capture state updated after each successful trigger

Verified stdin-triggered captures included:

- [/tmp/das-booth-captures/IMG_0001-2.JPG](/tmp/das-booth-captures/IMG_0001-2.JPG)
- [/tmp/das-booth-captures/IMG_0002-1.JPG](/tmp/das-booth-captures/IMG_0002-1.JPG)

### Browser keyboard triggering works through the same bridge path

The web UI now triggers mapped normalized inputs through the bridge instead of owning camera logic itself.

Verified browser/runtime behavior:

- browser `Space` triggers mapped `KEY_SPACE`
- browser `Enter` triggers mapped `KEY_ENTER`
- `KEY_SPACE` triggers still capture on the EOS M50
- `KEY_ENTER` triggers focus on the EOS M50

Verified bridge-triggered browser test capture:

- [/tmp/das-booth-captures/IMG_0001-3.JPG](/tmp/das_booth-captures/IMG_0001-3.JPG)

This preserves the intended split:

- browser sends normalized input IDs
- bridge remains the only place that executes Canon camera actions

## Observed Runtime Behavior

### Camera ownership conflicts still matter

One early verification attempt failed with `EDSDK error 0xC0` while an older bridge process still held camera ownership.

After the stale bridge process was stopped, repeated triggers succeeded.

Interpretation:

- input triggering works
- camera ownership still needs to be treated as exclusive
- future hardening should make bridge-busy states clearer

### Autofocus result events are still not trustworthy enough on their own

As in earlier phases, autofocus often completed operationally even when no explicit autofocus result event arrived before timeout.

The current proven boring path remains:

- send autofocus half-press
- wait briefly for result events
- continue when the camera accepted the half-press even if no explicit autofocus result event arrives

### Session-open latency is still noticeable

Phase 4 did not change the underlying EDSDK session-open cost.

Observed successful timings during this phase still included both faster and slower opens such as:

- `654 ms`
- `656 ms`
- `659 ms`
- `7713 ms`

This input-trigger path is working, but it is not instant.

## Phase Exit Decision

Phase 4 is closed.

The repo now has a real and hardware-verified normalized input path, which is enough to begin Phase 5 reliability hardening.
