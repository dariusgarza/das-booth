const DEFAULT_API_BASE = "http://127.0.0.1:8787";
const API_BASE_STORAGE_KEY = "das_booth_api_base";
const DEFAULT_DISCOVERY_SECONDS = 10;
const KEYBOARD_TRIGGER_COOLDOWN_MS = 1200;

const state = {
  apiBase: localStorage.getItem(API_BASE_STORAGE_KEY) || DEFAULT_API_BASE,
  apiEpoch: 0,
  liveViewActive: false,
  liveViewDetail: "",
  liveViewRecoveryAction: "",
  previewRequestInFlight: false,
  previewAbortController: null,
  previewObjectUrl: null,
  keyboardTriggerBusy: false,
  keyboardCooldownUntil: 0,
  lastTriggeredInput: "",
  timers: {
    camera: null,
    liveView: null,
    operation: null,
    preview: null,
    lastCapture: null,
    health: null,
  },
  inFlight: {
    camera: false,
    liveView: false,
    operation: false,
    lastCapture: false,
    health: false,
    mappings: false,
  },
};

const elements = {
  apiForm: document.querySelector("#api-form"),
  apiBase: document.querySelector("#api-base"),
  apiCurrent: document.querySelector("#api-current"),
  refreshAll: document.querySelector("#refresh-all"),
  bridgeHealth: document.querySelector("#bridge-health"),
  cameraStatus: document.querySelector("#camera-status"),
  liveViewStatus: document.querySelector("#live-view-status"),
  operationStatus: document.querySelector("#operation-status"),
  bridgeApiTarget: document.querySelector("#bridge-api-target"),
  cameraDetail: document.querySelector("#camera-detail"),
  cameraName: document.querySelector("#camera-name"),
  cameraPort: document.querySelector("#camera-port"),
  actionDetail: document.querySelector("#action-detail"),
  operationDetail: document.querySelector("#operation-detail"),
  focusButton: document.querySelector("#focus-button"),
  captureButton: document.querySelector("#capture-button"),
  startLiveViewButton: document.querySelector("#start-live-view-button"),
  stopLiveViewButton: document.querySelector("#stop-live-view-button"),
  outputDir: document.querySelector("#output-dir"),
  captureAutofocus: document.querySelector("#capture-autofocus"),
  allowAutofocusFailure: document.querySelector("#allow-autofocus-failure"),
  inputTriggerForm: document.querySelector("#input-trigger-form"),
  inputTriggerId: document.querySelector("#input-trigger-id"),
  triggerInputButton: document.querySelector("#trigger-input-button"),
  triggerSpaceButton: document.querySelector("#trigger-space-button"),
  triggerEnterButton: document.querySelector("#trigger-enter-button"),
  keyboardArmedStatus: document.querySelector("#keyboard-armed-status"),
  lastTriggeredInput: document.querySelector("#last-triggered-input"),
  keyboardTriggerHint: document.querySelector("#keyboard-trigger-hint"),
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

function normalizeApiBase(value) {
  const trimmed = String(value || "").trim();
  return (trimmed || DEFAULT_API_BASE).replace(/\/+$/, "");
}

function buildApiUrlForBase(base, path, cacheBust = false) {
  const normalizedBase = normalizeApiBase(base);
  if (!cacheBust) {
    return `${normalizedBase}${path}`;
  }
  return `${normalizedBase}${path}?ts=${Date.now()}`;
}

function buildApiUrl(path, cacheBust = false) {
  return buildApiUrlForBase(state.apiBase, path, cacheBust);
}

function currentApiContext() {
  return {
    base: state.apiBase,
    epoch: state.apiEpoch,
  };
}

function isStaleApiContext(context) {
  return !context || context.epoch !== state.apiEpoch || context.base !== state.apiBase;
}

function ensureSentence(text) {
  const trimmed = String(text || "").trim();
  if (!trimmed) {
    return "";
  }
  return /[.!?]$/.test(trimmed) ? trimmed : `${trimmed}.`;
}

function describeRecoveryAction(action) {
  switch (action) {
    case "start_live_view":
      return "Start live view.";
    case "restart_live_view":
      return "Restart live view.";
    case "retry_frame":
      return "Retry the frame in a moment.";
    default:
      return "";
  }
}

function formatDetail(detail, recoveryAction = "") {
  const base = ensureSentence(detail);
  const hint = describeRecoveryAction(recoveryAction);
  if (!hint) {
    return base || "Request failed.";
  }
  if (!base) {
    return hint;
  }
  return `${base} Next: ${hint.charAt(0).toLowerCase()}${hint.slice(1)}`;
}

function createApiError(response, payload, fallbackDetail = "") {
  const error = new Error(
    formatDetail(payload?.detail || payload?.status || fallbackDetail || response.statusText, payload?.recoveryAction),
  );
  error.httpStatus = response.status;
  error.status = payload?.status || "";
  error.detail = payload?.detail || payload?.status || fallbackDetail || response.statusText;
  error.recoveryAction = payload?.recoveryAction || "";
  error.payload = payload;
  return error;
}

async function requestJsonAtBase(base, path, options = {}) {
  const response = await fetch(buildApiUrlForBase(base, path), {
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
    throw createApiError(response, payload, `Request to ${path} failed`);
  }

  return payload;
}

async function requestJson(path, options = {}, context = currentApiContext()) {
  return requestJsonAtBase(context.base, path, options);
}

function setStatusPill(element, text, tone) {
  element.textContent = text;
  element.classList.remove("ok", "warn", "idle");
  element.classList.add(tone);
}

function setActionDetail(message) {
  elements.actionDetail.textContent = message;
}

function setApiTarget(base) {
  elements.apiBase.value = base;
  elements.apiCurrent.textContent = `Current target: ${base}`;
  elements.bridgeApiTarget.textContent = base;
}

function setPreviewMessage(message, placeholder = message) {
  elements.previewCaption.textContent = message;
  elements.previewPlaceholder.textContent = placeholder;
}

function setLastTriggeredInput(inputId, detail = "") {
  state.lastTriggeredInput = inputId || "";
  if (!inputId) {
    elements.lastTriggeredInput.textContent = "None yet";
    return;
  }

  elements.lastTriggeredInput.textContent = detail ? `${inputId} (${detail})` : inputId;
}

function setPreviewVisibility(showImage) {
  elements.previewImage.hidden = !showImage;
  elements.previewPlaceholder.hidden = showImage;
}

function revokePreviewObjectUrl() {
  if (!state.previewObjectUrl) {
    return;
  }
  URL.revokeObjectURL(state.previewObjectUrl);
  state.previewObjectUrl = null;
}

function cancelPreviewRequest() {
  if (!state.previewAbortController) {
    return;
  }
  state.previewAbortController.abort();
  state.previewAbortController = null;
}

function clearPreviewFrame() {
  revokePreviewObjectUrl();
  elements.previewImage.removeAttribute("src");
  setPreviewVisibility(false);
}

function isGenericActiveLiveViewDetail(detail) {
  return detail === "live view session is active";
}

function setLastCaptureVisibility(showImage) {
  elements.lastCaptureImage.hidden = !showImage;
  elements.lastCapturePlaceholder.hidden = showImage;
}

function isBrowserRenderableCapture(path) {
  return /\.(jpe?g|png|gif|webp)$/i.test(path || "");
}

function describeMappingAction(action) {
  if (!action) {
    return "-";
  }

  if (typeof action === "string") {
    return action;
  }

  const type = action.type || "UNKNOWN";
  if (type === "CAPTURE") {
    const autofocus = action.autofocus === false ? "manual" : "autofocus";
    return `${type} (${autofocus})`;
  }

  return type;
}

function updateLiveViewControls(recoveryAction = "") {
  state.liveViewRecoveryAction = recoveryAction || "";
  elements.startLiveViewButton.textContent =
    recoveryAction === "restart_live_view" ? "Restart live view" : "Start live view";
}

function resetInFlightState() {
  Object.keys(state.inFlight).forEach((key) => {
    state.inFlight[key] = false;
  });
}

function setLiveViewActive(active, options = {}) {
  const { resetCaption = true } = options;
  const wasActive = state.liveViewActive;
  state.liveViewActive = active;
  if (!active) {
    state.previewRequestInFlight = false;
    cancelPreviewRequest();
    clearPreviewFrame();
    if (resetCaption) {
      setPreviewMessage("Live view inactive.", "Start live view to request EVF frames from the bridge.");
    }
    return;
  }

  if (!wasActive) {
    schedulePreviewFrame(0);
  }
}

function setBusy(button, busy) {
  button.disabled = busy;
}

function updateKeyboardStatus() {
  const hasPageFocus = document.hasFocus();
  const editableFocused = isEditableElement(document.activeElement);
  const coolingDown = Date.now() < state.keyboardCooldownUntil;

  if (!hasPageFocus) {
    setStatusPill(elements.keyboardArmedStatus, "Inactive", "idle");
    elements.keyboardTriggerHint.textContent = "Click the browser window to re-arm keyboard triggers.";
    return;
  }

  if (editableFocused) {
    setStatusPill(elements.keyboardArmedStatus, "Typing", "idle");
    elements.keyboardTriggerHint.textContent = "Leave text fields to arm Space and Enter triggers.";
    return;
  }

  if (state.keyboardTriggerBusy) {
    setStatusPill(elements.keyboardArmedStatus, "Triggering", "warn");
    elements.keyboardTriggerHint.textContent = "Waiting for the bridge to finish the current mapped action.";
    return;
  }

  if (coolingDown) {
    setStatusPill(elements.keyboardArmedStatus, "Cooldown", "warn");
    elements.keyboardTriggerHint.textContent = "Short cooldown is active to avoid duplicate shots.";
    return;
  }

  setStatusPill(elements.keyboardArmedStatus, "Armed", "ok");
  elements.keyboardTriggerHint.textContent = "Press Space for capture or Enter for focus.";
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
  const context = currentApiContext();
  state.inFlight.health = true;
  try {
    const payload = await requestJson("/health", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
    const label = payload?.ok ? "Reachable" : "Unavailable";
    setStatusPill(elements.bridgeHealth, label, payload?.ok ? "ok" : "warn");
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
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
  const context = currentApiContext();
  state.inFlight.camera = true;
  try {
    const payload = await requestJson("/camera", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
    const connected = payload?.status === "connected" && payload?.cameras?.length;
    const camera = payload?.cameras?.[0];
    setStatusPill(elements.cameraStatus, connected ? "Connected" : "Disconnected", connected ? "ok" : "idle");
    elements.cameraDetail.textContent = payload?.detail || "No camera detail reported.";
    elements.cameraName.textContent = camera?.deviceDescription || "No camera detected";
    elements.cameraPort.textContent = camera?.portName || "-";
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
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
  const context = currentApiContext();
  state.inFlight.liveView = true;
  try {
    const payload = await requestJson("/camera/live-view", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
    const active = Boolean(payload?.active);
    setLiveViewActive(active);
    const formattedDetail = formatDetail(payload?.detail || "Live view status unavailable.", payload?.recoveryAction);
    updateLiveViewControls(payload?.recoveryAction || "");
    setStatusPill(elements.liveViewStatus, active ? "Active" : "Inactive", active ? "ok" : "idle");
    if (active) {
      if (!state.liveViewDetail || isGenericActiveLiveViewDetail(payload?.detail || "")) {
        state.liveViewDetail = "Live preview streaming.";
      }
      if (!elements.previewImage.hidden) {
        elements.previewCaption.textContent = state.liveViewDetail;
      } else {
        setPreviewMessage(state.liveViewDetail, "Waiting for the next EVF frame from the bridge.");
      }
    } else {
      state.liveViewDetail = formattedDetail;
      setPreviewMessage(state.liveViewDetail, state.liveViewDetail);
    }
    if (payload?.camera?.deviceDescription) {
      elements.cameraName.textContent = payload.camera.deviceDescription;
    }
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
    setLiveViewActive(false);
    state.liveViewDetail = error.message;
    updateLiveViewControls(error.recoveryAction || "");
    setStatusPill(elements.liveViewStatus, "Error", "warn");
    setPreviewMessage(error.message);
  } finally {
    state.inFlight.liveView = false;
  }
}

async function refreshOperationStatus() {
  if (state.inFlight.operation) {
    return;
  }
  const context = currentApiContext();
  state.inFlight.operation = true;
  try {
    const payload = await requestJson("/camera/operation", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
    const active = Boolean(payload?.active);
    setStatusPill(elements.operationStatus, active ? "Busy" : "Idle", active ? "warn" : "idle");
    elements.operationDetail.textContent = payload?.detail || (active ? "Bridge work in flight." : "Bridge idle.");
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
    setStatusPill(elements.operationStatus, "Error", "warn");
    elements.operationDetail.textContent = error.message;
  } finally {
    state.inFlight.operation = false;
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

async function refreshPreviewFrame() {
  if (!state.liveViewActive || state.previewRequestInFlight) {
    return;
  }

  const context = currentApiContext();
  const controller = new AbortController();
  state.previewRequestInFlight = true;
  state.previewAbortController = controller;
  try {
    const response = await fetch(buildApiUrlForBase(context.base, "/camera/live-view/frame", true), {
      cache: "no-store",
      signal: controller.signal,
    });
    if (isStaleApiContext(context)) {
      return;
    }
    const contentType = response.headers.get("content-type") || "";
    if (!response.ok || !contentType.startsWith("image/")) {
      let payload = null;
      const text = await response.text();
      if (text) {
        try {
          payload = JSON.parse(text);
        } catch (error) {
          payload = null;
        }
      }
      throw createApiError(response, payload, "Live view frame request failed");
    }

    const blob = await response.blob();
    if (isStaleApiContext(context)) {
      return;
    }
    revokePreviewObjectUrl();
    state.previewObjectUrl = URL.createObjectURL(blob);
    elements.previewImage.src = state.previewObjectUrl;
    setPreviewVisibility(true);
    state.liveViewDetail = "Live preview streaming.";
    elements.previewCaption.textContent = state.liveViewDetail;
    schedulePreviewFrame();
  } catch (error) {
    if (error.name === "AbortError" || isStaleApiContext(context)) {
      return;
    }
    if (error.recoveryAction === "restart_live_view" || error.recoveryAction === "start_live_view") {
      setLiveViewActive(false, { resetCaption: false });
      updateLiveViewControls(error.recoveryAction);
      window.setTimeout(() => {
        refreshLiveViewStatus();
      }, 0);
    } else {
      clearPreviewFrame();
    }
    state.liveViewDetail = error.message;
    setPreviewMessage(error.message);
    schedulePreviewFrame(error.recoveryAction === "retry_frame" ? 900 : 1800);
  } finally {
    if (state.previewAbortController === controller) {
      state.previewAbortController = null;
    }
    state.previewRequestInFlight = false;
  }
}

async function refreshLastCapture() {
  if (state.inFlight.lastCapture) {
    return;
  }
  const context = currentApiContext();
  state.inFlight.lastCapture = true;
  try {
    const payload = await requestJson("/camera/last-capture", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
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
    elements.lastCaptureDetail.textContent = formatDetail(result.detail || "Capture finished.", result.recoveryAction);
    if (isBrowserRenderableCapture(result.savedPath)) {
      elements.lastCaptureImage.src = buildApiUrl("/camera/last-capture/file", true);
    } else {
      setLastCaptureVisibility(false);
      elements.lastCapturePlaceholder.textContent =
        "Captured successfully, but the saved file format is not browser-renderable. The saved path is shown below.";
    }
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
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
  const context = currentApiContext();
  state.inFlight.mappings = true;
  try {
    const payload = await requestJson("/input-mappings", {}, context);
    if (isStaleApiContext(context)) {
      return;
    }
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
            <td>${describeMappingAction(mapping.action)}</td>
            <td>${mapping.source || "-"}</td>
          </tr>
        `,
      )
      .join("");
  } catch (error) {
    if (isStaleApiContext(context)) {
      return;
    }
    elements.mappingsBody.innerHTML = `<tr><td colspan="3">${error.message}</td></tr>`;
  } finally {
    state.inFlight.mappings = false;
  }
}

async function refreshAll() {
  await Promise.all([
    refreshHealth(),
    refreshCamera(),
    refreshLiveViewStatus(),
    refreshOperationStatus(),
    refreshLastCapture(),
    refreshMappings(),
  ]);
}

async function postFocus() {
  const context = currentApiContext();
  const payload = await requestJson(
    "/camera/focus",
    {
      method: "POST",
      body: JSON.stringify({
        autofocusTimeoutSeconds: 5,
        discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
      }),
    },
    context,
  );
  if (isStaleApiContext(context)) {
    return;
  }
  setActionDetail(formatDetail(payload?.detail || "Focus command accepted."));
  await Promise.all([refreshCamera(), refreshLiveViewStatus(), refreshOperationStatus()]);
}

async function postCapture() {
  const context = currentApiContext();
  const payload = await requestJson(
    "/camera/capture",
    {
      method: "POST",
      body: JSON.stringify({
        outputDir: elements.outputDir.value.trim() || "/tmp/das-booth-captures",
        autofocus: elements.captureAutofocus.checked,
        allowAutofocusFailure: elements.allowAutofocusFailure.checked,
        discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
      }),
    },
    context,
  );
  if (isStaleApiContext(context)) {
    return;
  }
  setActionDetail(formatDetail(payload?.detail || "Capture command accepted.", payload?.recoveryAction));
  await Promise.all([refreshLastCapture(), refreshLiveViewStatus(), refreshCamera(), refreshOperationStatus()]);
}

async function postInputTrigger(inputId) {
  if (!inputId) {
    throw new Error("Input ID is required.");
  }
  const context = currentApiContext();
  setLastTriggeredInput(inputId, "sending");
  const payload = await requestJson(
    "/input/trigger",
    {
      method: "POST",
      body: JSON.stringify({
        input: inputId,
      }),
    },
    context,
  );
  if (isStaleApiContext(context)) {
    return;
  }
  setLastTriggeredInput(inputId, "sent");
  setActionDetail(formatDetail(payload?.detail || `Triggered mapped input ${inputId}.`, payload?.recoveryAction));
  await Promise.all([refreshLastCapture(), refreshLiveViewStatus(), refreshCamera(), refreshOperationStatus(), refreshMappings()]);
}

function isEditableElement(element) {
  if (!element) {
    return false;
  }

  if (element instanceof HTMLElement && element.isContentEditable) {
    return true;
  }

  const tagName = element.tagName;
  return tagName === "INPUT" || tagName === "TEXTAREA" || tagName === "SELECT";
}

async function triggerKeyboardMappedInput(inputId) {
  if (state.keyboardTriggerBusy || Date.now() < state.keyboardCooldownUntil) {
    updateKeyboardStatus();
    return;
  }

  state.keyboardTriggerBusy = true;
  updateKeyboardStatus();
  elements.inputTriggerId.value = inputId;
  try {
    await postInputTrigger(inputId);
  } catch (error) {
    setLastTriggeredInput(inputId, "failed");
    setActionDetail(`${inputId} trigger failed: ${error.message}`);
  } finally {
    state.keyboardTriggerBusy = false;
    state.keyboardCooldownUntil = Date.now() + KEYBOARD_TRIGGER_COOLDOWN_MS;
    updateKeyboardStatus();
    window.setTimeout(updateKeyboardStatus, KEYBOARD_TRIGGER_COOLDOWN_MS + 25);
  }
}

function handleDocumentKeydown(event) {
  if (event.defaultPrevented || event.repeat) {
    return;
  }
  if (event.metaKey || event.ctrlKey || event.altKey) {
    return;
  }
  if (isEditableElement(event.target) || isEditableElement(document.activeElement)) {
    updateKeyboardStatus();
    return;
  }

  const isSpace = event.code === "Space" || event.key === " ";
  if (isSpace) {
    event.preventDefault();
    triggerKeyboardMappedInput("KEY_SPACE");
    return;
  }

  const isEnter = event.code === "Enter" || event.code === "NumpadEnter" || event.key === "Enter";
  if (isEnter) {
    event.preventDefault();
    triggerKeyboardMappedInput("KEY_ENTER");
  }
}

async function startLiveView() {
  const context = currentApiContext();
  const payload = await requestJson(
    "/camera/live-view/start",
    {
      method: "POST",
      body: JSON.stringify({
        discoverySeconds: DEFAULT_DISCOVERY_SECONDS,
      }),
    },
    context,
  );
  if (isStaleApiContext(context)) {
    return;
  }
  setActionDetail(formatDetail(payload?.detail || "Live view started.", payload?.recoveryAction));
  await Promise.all([refreshLiveViewStatus(), refreshOperationStatus()]);
  refreshPreviewFrame();
}

async function stopLiveView() {
  const context = currentApiContext();
  const payload = await requestJson(
    "/camera/live-view/stop",
    {
      method: "POST",
      body: JSON.stringify({}),
    },
    context,
  );
  if (isStaleApiContext(context)) {
    return;
  }
  setActionDetail(formatDetail(payload?.detail || "Live view stopped."));
  await Promise.all([refreshLiveViewStatus(), refreshOperationStatus()]);
}

function installTimers() {
  clearTimers();
  state.timers.health = window.setInterval(refreshHealth, 30000);
  state.timers.camera = window.setInterval(refreshCamera, 12000);
  state.timers.liveView = window.setInterval(refreshLiveViewStatus, 3000);
  state.timers.operation = window.setInterval(refreshOperationStatus, 1500);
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

function resetStatusSurface() {
  setStatusPill(elements.bridgeHealth, "Checking", "idle");
  setStatusPill(elements.cameraStatus, "Unknown", "idle");
  setStatusPill(elements.liveViewStatus, "Inactive", "idle");
  setStatusPill(elements.operationStatus, "Idle", "idle");
  elements.cameraDetail.textContent = "Waiting for bridge response.";
  elements.cameraName.textContent = "No camera detected";
  elements.cameraPort.textContent = "-";
  elements.operationDetail.textContent = "Waiting for bridge response.";
}

function applyApiBase(value) {
  state.apiBase = normalizeApiBase(value);
  state.apiEpoch += 1;
  resetInFlightState();
  clearTimers();
  state.liveViewActive = false;
  state.liveViewDetail = "";
  state.previewRequestInFlight = false;
  cancelPreviewRequest();
  updateLiveViewControls("");
  localStorage.setItem(API_BASE_STORAGE_KEY, state.apiBase);
  setApiTarget(state.apiBase);
  setActionDetail(`Using bridge API at ${state.apiBase}`);
  clearPreviewFrame();
  setPreviewMessage("Live view inactive.", "Start live view to request EVF frames from the bridge.");
  setLastCaptureVisibility(false);
  resetStatusSurface();
  refreshAll();
  installTimers();
  updateKeyboardStatus();
}

async function probeApiBase(base) {
  try {
    const payload = await requestJsonAtBase(base, "/health");
    return Boolean(payload?.ok);
  } catch (error) {
    return false;
  }
}

async function initializeApp() {
  let initialBase = state.apiBase;
  if (initialBase !== DEFAULT_API_BASE) {
    const storedBaseReachable = await probeApiBase(initialBase);
    if (!storedBaseReachable) {
      const defaultBaseReachable = await probeApiBase(DEFAULT_API_BASE);
      if (defaultBaseReachable) {
        initialBase = DEFAULT_API_BASE;
      }
    }
  }

  applyApiBase(initialBase);
}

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

elements.inputTriggerForm.addEventListener("submit", (event) => {
  event.preventDefault();
  runButtonAction(elements.triggerInputButton, () => postInputTrigger(elements.inputTriggerId.value.trim())).catch(
    (error) => {
      setActionDetail(`Input trigger failed: ${error.message}`);
    },
  );
});

elements.triggerSpaceButton.addEventListener("click", () => {
  elements.inputTriggerId.value = "KEY_SPACE";
  runButtonAction(elements.triggerSpaceButton, () => postInputTrigger("KEY_SPACE")).catch((error) => {
    setActionDetail(`KEY_SPACE trigger failed: ${error.message}`);
  });
});

elements.triggerEnterButton.addEventListener("click", () => {
  elements.inputTriggerId.value = "KEY_ENTER";
  runButtonAction(elements.triggerEnterButton, () => postInputTrigger("KEY_ENTER")).catch((error) => {
    setActionDetail(`KEY_ENTER trigger failed: ${error.message}`);
  });
});

window.addEventListener("keydown", handleDocumentKeydown, { capture: true });
window.addEventListener("focus", updateKeyboardStatus);
window.addEventListener("blur", updateKeyboardStatus);
document.addEventListener("focusin", updateKeyboardStatus);
document.addEventListener("focusout", () => {
  window.setTimeout(updateKeyboardStatus, 0);
});
document.addEventListener("pointerdown", () => {
  window.setTimeout(updateKeyboardStatus, 0);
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

setLastTriggeredInput("");
initializeApp();
