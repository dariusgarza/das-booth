const DEFAULT_API_BASE = "http://127.0.0.1:8787";
const API_BASE_STORAGE_KEY = "das_booth_api_base";
const DEFAULT_DISCOVERY_SECONDS = 10;

const state = {
  apiBase: localStorage.getItem(API_BASE_STORAGE_KEY) || DEFAULT_API_BASE,
  liveViewActive: false,
  previewRequestInFlight: false,
  timers: {
    camera: null,
    liveView: null,
    preview: null,
    lastCapture: null,
    health: null,
  },
  inFlight: {
    camera: false,
    liveView: false,
    lastCapture: false,
    health: false,
    mappings: false,
  },
};

const elements = {
  apiForm: document.querySelector("#api-form"),
  apiBase: document.querySelector("#api-base"),
  refreshAll: document.querySelector("#refresh-all"),
  bridgeHealth: document.querySelector("#bridge-health"),
  cameraStatus: document.querySelector("#camera-status"),
  liveViewStatus: document.querySelector("#live-view-status"),
  cameraDetail: document.querySelector("#camera-detail"),
  cameraName: document.querySelector("#camera-name"),
  cameraPort: document.querySelector("#camera-port"),
  actionDetail: document.querySelector("#action-detail"),
  focusButton: document.querySelector("#focus-button"),
  captureButton: document.querySelector("#capture-button"),
  startLiveViewButton: document.querySelector("#start-live-view-button"),
  stopLiveViewButton: document.querySelector("#stop-live-view-button"),
  outputDir: document.querySelector("#output-dir"),
  captureAutofocus: document.querySelector("#capture-autofocus"),
  allowAutofocusFailure: document.querySelector("#allow-autofocus-failure"),
  previewCaption: document.querySelector("#preview-caption"),
  previewImage: document.querySelector("#preview-image"),
  previewPlaceholder: document.querySelector("#preview-placeholder"),
  lastCaptureMeta: document.querySelector("#last-capture-meta"),
  lastCapturePath: document.querySelector("#last-capture-path"),
  lastCaptureDetail: document.querySelector("#last-capture-detail"),
  lastCaptureImage: document.querySelector("#last-capture-image"),
  lastCapturePlaceholder: document.querySelector("#last-capture-placeholder"),
  mappingsBody: document.querySelector("#mappings-body"),
};

function buildApiUrl(path, cacheBust = false) {
  const base = state.apiBase.replace(/\/+$/, "");
  if (!cacheBust) {
    return `${base}${path}`;
  }
  return `${base}${path}?ts=${Date.now()}`;
}

async function requestJson(path, options = {}) {
  const response = await fetch(buildApiUrl(path), {
    ...options,
    headers: {
      "Content-Type": "application/json",
      ...(options.headers || {}),
    },
  });

  let payload = null;
  const text = await response.text();
  if (text) {
    try {
      payload = JSON.parse(text);
    } catch (error) {
      throw new Error(`Invalid JSON from ${path}`);
    }
  }

  if (!response.ok) {
    const detail = payload?.detail || payload?.status || response.statusText;
    throw new Error(detail);
  }

  return payload;
}

function setStatusPill(element, text, tone) {
  element.textContent = text;
  element.classList.remove("ok", "warn", "idle");
  element.classList.add(tone);
}

function setActionDetail(message) {
  elements.actionDetail.textContent = message;
}

function setPreviewVisibility(showImage) {
  elements.previewImage.hidden = !showImage;
  elements.previewPlaceholder.hidden = showImage;
}

function setLastCaptureVisibility(showImage) {
  elements.lastCaptureImage.hidden = !showImage;
  elements.lastCapturePlaceholder.hidden = showImage;
}

function isBrowserRenderableCapture(path) {
  return /\.(jpe?g|png|gif|webp)$/i.test(path || "");
}

function setLiveViewActive(active) {
  const wasActive = state.liveViewActive;
  state.liveViewActive = active;
  if (!active) {
    state.previewRequestInFlight = false;
    setPreviewVisibility(false);
    elements.previewCaption.textContent = "Live view inactive.";
    elements.previewImage.removeAttribute("src");
    return;
  }

  if (!wasActive) {
    schedulePreviewFrame(0);
  }
}

function setBusy(button, busy) {
  button.disabled = busy;
}

async function runButtonAction(button, action) {
  setBusy(button, true);
  try {
    await action();
  } finally {
    setBusy(button, false);
  }
}

async function refreshHealth() {
  if (state.inFlight.health) {
    return;
  }
  state.inFlight.health = true;
  try {
    const payload = await requestJson("/health");
    const label = payload?.ok ? "Reachable" : "Unavailable";
    setStatusPill(elements.bridgeHealth, label, payload?.ok ? "ok" : "warn");
  } catch (error) {
    setStatusPill(elements.bridgeHealth, "Offline", "warn");
    setActionDetail(`Bridge health check failed: ${error.message}`);
  } finally {
    state.inFlight.health = false;
  }
}

async function refreshCamera() {
  if (state.liveViewActive) {
    return;
  }
  if (state.inFlight.camera) {
    return;
  }
  state.inFlight.camera = true;
  try {
    const payload = await requestJson("/camera");
    const connected = payload?.status === "connected" && payload?.cameras?.length;
    const camera = payload?.cameras?.[0];
    setStatusPill(elements.cameraStatus, connected ? "Connected" : "Disconnected", connected ? "ok" : "idle");
    elements.cameraDetail.textContent = payload?.detail || "No camera detail reported.";
    elements.cameraName.textContent = camera?.deviceDescription || "No camera detected";
    elements.cameraPort.textContent = camera?.portName || "-";
  } catch (error) {
    setStatusPill(elements.cameraStatus, "Error", "warn");
    elements.cameraDetail.textContent = error.message;
    elements.cameraName.textContent = "Unknown";
    elements.cameraPort.textContent = "-";
  } finally {
    state.inFlight.camera = false;
  }
}

async function refreshLiveViewStatus() {
  if (state.inFlight.liveView) {
    return;
  }
  state.inFlight.liveView = true;
  try {
    const payload = await requestJson("/camera/live-view");
    const active = Boolean(payload?.active);
    setLiveViewActive(active);
    setStatusPill(elements.liveViewStatus, active ? "Active" : "Inactive", active ? "ok" : "idle");
    elements.previewCaption.textContent = payload?.detail || "Live view status unavailable.";
    if (payload?.camera?.deviceDescription) {
      elements.cameraName.textContent = payload.camera.deviceDescription;
    }
  } catch (error) {
    setLiveViewActive(false);
    setStatusPill(elements.liveViewStatus, "Error", "warn");
    elements.previewCaption.textContent = error.message;
  } finally {
    state.inFlight.liveView = false;
  }
}

function schedulePreviewFrame(delayMs = 1200) {
  if (state.timers.preview) {
    window.clearTimeout(state.timers.preview);
    state.timers.preview = null;
  }

  if (!state.liveViewActive) {
    return;
  }

  state.timers.preview = window.setTimeout(refreshPreviewFrame, delayMs);
}

function refreshPreviewFrame() {
  if (!state.liveViewActive || state.previewRequestInFlight) {
    return;
  }

  state.previewRequestInFlight = true;
  elements.previewImage.src = buildApiUrl("/camera/live-view/frame", true);
}

async function refreshLastCapture() {
  if (state.inFlight.lastCapture) {
    return;
  }
  state.inFlight.lastCapture = true;
  try {
    const payload = await requestJson("/camera/last-capture");
    if (!payload?.hasCapture) {
      elements.lastCaptureMeta.textContent = "No capture recorded yet.";
      elements.lastCapturePath.textContent = "-";
      elements.lastCaptureDetail.textContent = "Waiting for capture data.";
      setLastCaptureVisibility(false);
      return;
    }

    const result = payload.result || {};
    elements.lastCaptureMeta.textContent = result.camera?.deviceDescription
      ? `Latest result from ${result.camera.deviceDescription}`
      : "Latest saved capture";
    elements.lastCapturePath.textContent = result.savedPath || "-";
    elements.lastCaptureDetail.textContent = result.detail || "Capture finished.";
    if (isBrowserRenderableCapture(result.savedPath)) {
      elements.lastCaptureImage.src = buildApiUrl("/camera/last-capture/file", true);
    } else {
      setLastCaptureVisibility(false);
      elements.lastCapturePlaceholder.textContent =
        "Captured successfully, but the saved file format is not browser-renderable. The saved path is shown below.";
    }
  } catch (error) {
    elements.lastCaptureMeta.textContent = "Capture status unavailable.";
    elements.lastCaptureDetail.textContent = error.message;
    setLastCaptureVisibility(false);
  } finally {
    state.inFlight.lastCapture = false;
  }
}

async function refreshMappings() {
  if (state.inFlight.mappings) {
    return;
  }
  state.inFlight.mappings = true;
  try {
    const payload = await requestJson("/input-mappings");
    const mappings = payload?.mappings || [];
    if (!mappings.length) {
      elements.mappingsBody.innerHTML = '<tr><td colspan="3">No mappings configured.</td></tr>';
      return;
    }

    elements.mappingsBody.innerHTML = mappings
      .map(
        (mapping) => `
          <tr>
            <td>${mapping.input || "-"}</td>
            <td>${mapping.action || "-"}</td>
            <td>${mapping.source || "-"}</td>
          </tr>
        `,
      )
      .join("");
  } catch (error) {
    elements.mappingsBody.innerHTML = `<tr><td colspan="3">${error.message}</td></tr>`;
  } finally {
    state.inFlight.mappings = false;
  }
}

async function refreshAll() {
  await Promise.all([refreshHealth(), refreshCamera(), refreshLiveViewStatus(), refreshLastCapture(), refreshMappings()]);
}

async function postFocus() {
  const payload = await requestJson("/camera/focus", {
    method: "POST",
    body: JSON.stringify({
      autofocusTimeoutSeconds: 5,
      discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
    }),
  });
  setActionDetail(payload?.detail || "Focus command accepted.");
  await Promise.all([refreshCamera(), refreshLiveViewStatus()]);
}

async function postCapture() {
  const payload = await requestJson("/camera/capture", {
    method: "POST",
    body: JSON.stringify({
      outputDir: elements.outputDir.value.trim() || "/tmp/das-booth-captures",
      autofocus: elements.captureAutofocus.checked,
      allowAutofocusFailure: elements.allowAutofocusFailure.checked,
      discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
    }),
  });
  setActionDetail(payload?.detail || "Capture command accepted.");
  await Promise.all([refreshLastCapture(), refreshLiveViewStatus(), refreshCamera()]);
}

async function startLiveView() {
  const payload = await requestJson("/camera/live-view/start", {
    method: "POST",
    body: JSON.stringify({
      discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
    }),
  });
  setActionDetail(payload?.detail || "Live view started.");
  await refreshLiveViewStatus();
  refreshPreviewFrame();
}

async function stopLiveView() {
  const payload = await requestJson("/camera/live-view/stop", {
    method: "POST",
    body: JSON.stringify({}),
  });
  setActionDetail(payload?.detail || "Live view stopped.");
  await refreshLiveViewStatus();
}

function installTimers() {
  clearTimers();
  state.timers.health = window.setInterval(refreshHealth, 30000);
  state.timers.camera = window.setInterval(refreshCamera, 12000);
  state.timers.liveView = window.setInterval(refreshLiveViewStatus, 3000);
  state.timers.lastCapture = window.setInterval(refreshLastCapture, 6000);
  schedulePreviewFrame();
}

function clearTimers() {
  Object.keys(state.timers).forEach((key) => {
    if (state.timers[key]) {
      window.clearTimeout(state.timers[key]);
      state.timers[key] = null;
    }
  });
}

function applyApiBase(value) {
  state.apiBase = value.replace(/\/+$/, "");
  localStorage.setItem(API_BASE_STORAGE_KEY, state.apiBase);
  elements.apiBase.value = state.apiBase;
  setActionDetail(`Using bridge API at ${state.apiBase}`);
  setPreviewVisibility(false);
  setLastCaptureVisibility(false);
  refreshAll();
  installTimers();
}

elements.previewImage.addEventListener("load", () => {
  state.previewRequestInFlight = false;
  setPreviewVisibility(true);
  schedulePreviewFrame();
});

elements.previewImage.addEventListener("error", () => {
  state.previewRequestInFlight = false;
  setPreviewVisibility(false);
  elements.previewCaption.textContent = "Live view frame not ready yet.";
  schedulePreviewFrame(1800);
});

elements.lastCaptureImage.addEventListener("load", () => {
  setLastCaptureVisibility(true);
});

elements.lastCaptureImage.addEventListener("error", () => {
  setLastCaptureVisibility(false);
});

elements.apiForm.addEventListener("submit", (event) => {
  event.preventDefault();
  applyApiBase(elements.apiBase.value.trim() || DEFAULT_API_BASE);
});

elements.refreshAll.addEventListener("click", () => {
  refreshAll();
});

elements.focusButton.addEventListener("click", () => {
  runButtonAction(elements.focusButton, postFocus).catch((error) => {
    setActionDetail(`Focus failed: ${error.message}`);
  });
});

elements.captureButton.addEventListener("click", () => {
  runButtonAction(elements.captureButton, postCapture).catch((error) => {
    setActionDetail(`Capture failed: ${error.message}`);
  });
});

elements.startLiveViewButton.addEventListener("click", () => {
  runButtonAction(elements.startLiveViewButton, startLiveView).catch((error) => {
    setActionDetail(`Live view start failed: ${error.message}`);
  });
});

elements.stopLiveViewButton.addEventListener("click", () => {
  runButtonAction(elements.stopLiveViewButton, stopLiveView).catch((error) => {
    setActionDetail(`Live view stop failed: ${error.message}`);
  });
});

applyApiBase(state.apiBase);
