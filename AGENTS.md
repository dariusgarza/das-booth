# AGENTS

This repo is being built in phases.

## Ground Rules

- Do not fake camera features that are not verified against real hardware.
- Keep the architecture split between `camera-bridge` and `web-ui`.
- Treat external inputs as generic normalized events, not device-brand-specific logic.
- Prefer one boring working path over speculative completeness.
- Document assumptions when Canon SDK behavior is uncertain.

## Current Focus

Phase 1 is limited to:
- repo scaffold
- product and architecture docs
- native `camera-bridge` scaffold
- EDSDK initialization and camera enumeration

Do not build UI features until Phase 2 camera primitives exist.
