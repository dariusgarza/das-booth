# web-ui

Minimal dependency-free Phase 7 operator surface for the local camera bridge.

Current responsibilities:
- show bridge and camera connection state
- show live preview or placeholder
- send focus and capture commands through the bridge API
- load input mappings from `config/input-mappings.json` via the bridge
- show the active mapped inputs exposed by the bridge and provide explicit per-mapping test buttons
- show the last saved capture path and preview when the file is browser-renderable

## Running It

1. Start the app-host bridge API:

```bash
./build/camera-bridge/camera-bridge-app.app/Contents/MacOS/camera-bridge-app serve --port 8787
```

2. Open [index.html](/Users/goose/Documents/Playground/das_booth/web-ui/index.html) in a browser.

The UI defaults to `http://127.0.0.1:8787` and stores overrides in local browser storage.

## Notes

- The browser still does not talk to Canon EDSDK directly.
- Browser trigger testing stays on `POST /input/trigger`; there are no browser-owned hotkeys for camera actions.
- Focus uses the bridge autofocus path. When live view is active, the command stays inside the active bridge session.
- If the last saved file is not a browser-renderable image format, the UI still shows the saved path and result detail.
