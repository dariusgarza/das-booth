# Phase 8 Plan — NYE beta

Updated 2026-12-27. Target: a usable booth for December 31, 2026. Product decisions from the Photobooth project discussion; implementation and hardware validation are still pending.

## Start here

- Restore the existing Phase 7 build on the Mac before changing functionality. Locate the local repo, existing build and proprietary Canon EDSDK installation; reuse them where possible.
- Connect the Canon EOS M50 over USB and launch the signed non-sandbox macOS app host with `serve --port 8787 --hid-input`. Open `web-ui/index.html`.
- Verify clean live preview, autofocus attempt, full-resolution host-save capture, and Flipper Zero Bluetooth HID triggering. Phase 6 was hardware verified; Phase 7 was operator-surface cleanup. Do not treat old verification as proof that the current Mac setup still works.
- Preserve the camera bridge and verified native input ownership. Do not rewrite the camera integration or introduce brand-specific remote logic unnecessarily. Keep the existing Phase 7 diagnostics available as operator mode.

## Product direction

A remote-first photobooth, closer to a TV/controller interface and a photographic installation than a touchscreen kiosk. Guests should never have to approach the computer or use a mouse, touchscreen, or keyboard. The Flipper is the prototype controller, not a dependency for the product. Offline and local-first.

### Visual direction

Primary visual reference: [Teenage Engineering EP-35 user guide](https://teenage.engineering/guides/ep-35). Interpret the industrial graphic design principles into an original das booth interface, not a replica: disciplined grid, generous whitespace, clear hierarchy by scale, rectangular geometry, restrained transitions, functional orange accents, warm neutral surfaces, and precise linework.

**Typography is a requirement:** use a monospaced typeface as a deliberate part of the design language, especially for countdown numerals, shot counters, remote key hints and machine/status labels. Pair with oversized Helvetica-style sans-serif display typography for guest-facing messages and menu choices. Suggested offline-safe stack: Helvetica Neue, Helvetica, Arial, sans-serif; and SF Mono, Menlo, Monaco, monospace. Font pairing is provisional, not a requirement to use a particular commercial font. Keep labels legible across the room.

Suggested palette: Carbon #141414, Paper #F4F2EB, Silver #979797, Signal Orange #FF5C28. Light warm-neutral menus and dark photography views are a proposed direction, not a rigid requirement. Focus should be unmistakable by shape/position and contrast as well as color. Fullscreen imagery with almost no application chrome; photography dominates. Avoid SaaS-style panels, decorative cards, gradients, unnecessary prose, and busy touchscreen layouts. Visual design should be lightweight rather than a prerequisite to development.

### Illustration language

Reference: the instructional diagrams in the [EP-35 guide](https://teenage.engineering/guides/ep-35), particularly the button-control illustrations. Create original, simple industrial-manual-style pictograms: uniform black outlines, flat neutral-gray fills, clean orthographic silhouettes, minimal detail, no dimensional shading, and signal-orange accents that identify the action or active control. A little playful character is welcome; avoid copying the guide's exact icons, illustrations, or panel layouts.

Start with a minimal set of reusable illustrations: generic directional remote with OK highlighted for the welcome screen; single photo and four-frame strip pictograms for the session menu; directional/confirm/back hints where useful. Controls should be clear without depending exclusively on color. Use lightweight local vector assets, consistent stroke weights, and generous whitespace. Prioritize illustrations that communicate actual actions; avoid decorative filler. Keep this small for NYE and do not let illustration work delay reliable camera capture.

## Guest flow

1. **Welcome / attract screen:** after a configurable inactivity timeout (suggested default: 2 minutes), show a minimal welcome message and instruction to press OK to begin. Optional polish: shuffle a curated local folder of sample/attract photographs and cycle through them at a gentle configurable interval (suggested 8–12 seconds), with a subtle crossfade, slow Ken Burns-style pan/zoom (suggested scale 1.00–1.06 over each slide, avoid abrupt movement or cropping important faces), and persistent, legible start instruction that remains fixed while the background moves. Respect reduced-motion preferences by disabling pan/zoom and using a static background or simple transition. Never animate real live preview or captured-photo review this way. Use user-provided or appropriately licensed manually downloaded images; no live Unsplash API, internet, or remote image dependency. The slideshow must be nonblocking, stop immediately on OK, and fall back to the normal welcome screen if the folder is absent/empty or an image fails. Keep sample imagery separate from event captures; showing actual guest photos on the attract screen is not implied. This slideshow is optional polish, not a prerequisite for P0.
2. **Session menu:** two large choices, Single photo and Photo strip (four shots). Left/right or directional navigation changes focus; OK confirms. Do not activate merely on focus. Optional gallery is lower priority.
3. **Ready / live preview:** display clean live camera preview. OK starts the session. Back returns to the menu.
4. **Countdown:** large visible initial countdown (suggested default: 5 seconds). Back cancels before shutter action begins.
5. **Capture:** focus, capture real camera still, and signal actual shutter/capture completion visually (e.g. screen flash). Do not falsely indicate a successful photo before capture is confirmed. Show understandable busy/error state if necessary; allow safe recovery.
6. **Review:** display the resulting image or composite strip. After review, return to the session menu, where guests can choose either session again. OK may advance early; Back returns to menu. A configurable review timeout (suggested default: 10 seconds) can return automatically. Inactivity returns to welcome when idle, not during an active capture/session.

### Four-shot mode

- One visible countdown at the beginning of the session only.
- Four sequential focus → capture → actual capture feedback cycles, with a short configurable pose-change interval after each successful shot except the last (suggested default: 3 seconds). Resume live preview between shots where supported. Subtle four-dot progress indicator; do not show another big countdown for shots 2–4.
- Wait for each completed capture and confirmation of saved file before advancing. Keep the active camera session where feasible; Canon session-open latency has been variable. Do not overlap camera operations.
- Preserve all four original full-resolution files. Generate a separate vertical four-photo strip using the actual captures, then show the strip in review.
- If a capture fails, do not silently create an incomplete strip or discard originals. Provide a clear recoverable retry/cancel path; test behavior before shipping.
- Validate single-shot mode first. A reliable single-shot booth is preferable to a buggy four-shot feature.

## Remote navigation

Flipper Zero Bluetooth HID keyboard mode; generic hardware-independent logical events:

| Input | Guest action |
| --- | --- |
| Up / Down / Left / Right | Move focus / navigate the active menu; left/right for session selection |
| OK / Enter | Confirm focused option, begin session, or proceed from review |
| Back | Return to previous screen or cancel a pre-capture countdown |

No mouse, keyboard or touchscreen required for any guest workflow. Keyboard and other compatible Bluetooth remotes should use the same normalized action path. Verify actual Flipper-emitted key usages/codes and how Back is mapped; do not assume it is Escape or Backspace until tested.

Important: the currently verified native HID mapping is backtick → direct CAPTURE and equals → FOCUS. Extend the existing native input listener and bridge/API event path to support navigation and session initiation without allowing the old direct shutter action to bypass the countdown during booth mode. Keep app-host native HID ownership, bridge camera execution, and a single authoritative booth session controller; avoid double-executing events via both browser and native listeners. Reuse existing busy/recovery handling. Suppress held/repeated OK and rapid inputs during active operations. Actual camera shutter activation must go through the verified bridge, not a simulated browser capture.

## Operator mode

Retain the existing Phase 7 control/diagnostic interface (camera connection, live view, focus, capture, bridge status, mappings). Separate from fullscreen guest view. Provide minimal settings where feasible: inactivity timeout, countdown seconds, shot interval, review duration, event output directory, and remote mappings. Keep defaults configurable/persisted locally; no elaborate settings UI needed.

## Storage and scope

- Local, permanent event folder, not `/tmp/das-booth-captures`. Verify that all capture paths including remote-triggered sessions use the selected directory.
- Separate original photos from generated strips. Never overwrite or automatically delete originals; use collision-safe filenames.
- User will distribute photos via Dropbox manually after the party. No Dropbox integration needed.
- No email collection, QR sharing, printing, accounts, cloud services, subscriptions, internet dependency, or other post-beta sharing features.
- **P0:** reliable single-shot guest flow, remote navigation, welcome/menu, countdown and capture feedback, review/reset, durable local storage, operator access.
- **P1:** four-shot session and composite strip.
- **P2 (nice-to-have):** View all photos, a fullscreen gallery navigable with left/right. Defer if it threatens capture reliability or the deadline.
- **P3 (stretch / post-beta):** Optional dedicated das booth companion app running on the Flipper Zero itself, with a small monochrome screen that reflects booth state and uses its physical directional pad, OK and Back. Possible views: connected/ready, focused session choice, initial countdown, shot progress, review/continue, and connection loss or error. The host remains the authoritative session controller; the Flipper display reflects host-confirmed state rather than maintaining an independent capture sequence. Investigate a suitable bidirectional transport and whether it can coexist with the verified Bluetooth HID path; do not assume HID alone can receive application state. Preserve ordinary HID remote support for the Flipper and other compatible remotes, including as a fallback. This is explicitly not necessary for NYE or for P0–P2; scope it separately after the core booth is reliable.

## Suggested implementation and acceptance checks

1. Revalidate the existing build on the physical Mac; document findings and any blockers.
2. Define and implement explicit guest session states and normalized remote events; start with single-shot. Test navigation independently with a fake/mock bridge only for UI development, never present mocks as real hardware verification.
3. Confirm actual physical Flipper navigation, no double-triggering, countdown cancellation, real saved JPEG review, repeat sessions, and welcome timeout.
4. Add four-shot sequencing and strip output only after step 3 passes. Test repeat sessions, slow capture, interrupted capture, and original-file preservation.
5. Test camera disconnect/reconnect or known restart recovery, repeated/held buttons, extended operation, and offline use. Confirm that the event folder is durable and files can be opened after restarting the app.
6. Freeze features by December 30 if possible; reserve December 31 for hardware setup and rehearsal rather than feature development.

No new hardware or software claims are verified by these planning notes. Exact remote mappings, camera session behavior, and timing defaults need practical confirmation. Preserve the repository's existing architecture/constraints and document implementation findings in the repo.
