#include "edsdk_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "EDSDK.h"
#include "EDSDKErrors.h"

struct EventState {
  std::mutex mutex;
  std::vector<EdsDirectoryItemRef> pending_transfers;
  bool autofocus_result_received = false;
  EdsUInt32 autofocus_event_data = 0;
  bool capture_error_received = false;
  EdsUInt32 capture_error_event_data = 0;
  bool internal_error_received = false;
  EdsUInt32 internal_error_event_data = 0;
  bool shutdown_warning_received = false;
  EdsUInt32 shutdown_seconds = 0;

  ~EventState() {
    for (auto& transfer : pending_transfers) {
      if (transfer != nullptr) {
        EdsRelease(transfer);
        transfer = nullptr;
      }
    }
  }
};

struct EdsdkLiveViewSession::Impl {
  mutable std::mutex mutex;
  bool sdk_initialized = false;
  bool session_open = false;
  bool live_view_enabled = false;
  bool handlers_registered = false;
  bool has_original_output_device = false;
  EdsUInt32 original_output_device = 0;
  EdsCameraRef camera = nullptr;
  EventState event_state;
  CameraInfo camera_info;
  int camera_index = 0;
  int camera_discovery_seconds = 5;
  std::string inactive_reason = "inactive";
  std::string inactive_detail = "live view session is inactive";
};

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_camera_added {false};
thread_local const std::function<void(const BridgeDiagnostic&)>* g_diagnostic_callback = nullptr;
std::mutex g_sdk_mutex;
int g_sdk_ref_count = 0;

template <typename T>
void ReleaseRef(T& ref) {
  if (ref != nullptr) {
    EdsRelease(ref);
    ref = nullptr;
  }
}

template <typename T>
class RefLifetime {
 public:
  explicit RefLifetime(T& ref) : ref_(ref) {}

  ~RefLifetime() { ReleaseRef(ref_); }

 private:
  T& ref_;
};

class ScopedDiagnosticCallback {
 public:
  explicit ScopedDiagnosticCallback(const std::function<void(const BridgeDiagnostic&)>& callback)
      : previous_(g_diagnostic_callback) {
    if (callback) {
      g_diagnostic_callback = &callback;
    }
  }

  ~ScopedDiagnosticCallback() { g_diagnostic_callback = previous_; }

 private:
  const std::function<void(const BridgeDiagnostic&)>* previous_ = nullptr;
};

std::string FormatError(EdsError error) {
  std::ostringstream stream;
  stream << "EDSDK error 0x" << std::hex << std::uppercase << error;
  return stream.str();
}

std::string FormatElapsed(Clock::duration duration) {
  const auto milliseconds =
      std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
  return std::to_string(milliseconds) + " ms";
}

bool IsCameraBusyError(EdsError error) {
  return error == EDS_ERR_DEVICE_BUSY ||
         error == EDS_ERR_PTP_DEVICE_BUSY ||
         error == EDS_ERR_COMM_PORT_IS_IN_USE ||
         error == EDS_ERR_SESSION_ALREADY_OPEN;
}

bool IsCameraDisconnectedError(EdsError error) {
  return error == EDS_ERR_DEVICE_NOT_FOUND;
}

bool IsFatalLiveViewFailureStatus(std::string_view status) {
  return status == "disconnected" || status == "camera_busy" || status == "error";
}

std::string LiveViewRecoveryActionForInactiveReason(std::string_view inactive_reason) {
  if (inactive_reason == "session_reset") {
    return "restart_live_view";
  }
  if (inactive_reason == "stopped" || inactive_reason == "inactive") {
    return "start_live_view";
  }
  return "";
}

template <typename ResultT>
void SetCameraOperationError(ResultT& result, std::string_view detail_prefix, EdsError error) {
  if (IsCameraBusyError(error)) {
    result.status = "camera_busy";
    result.detail = std::string(detail_prefix) +
                    ": camera is busy, already owned by another process, or Canon communication is already in use (" +
                    FormatError(error) + ")";
    return;
  }

  if (IsCameraDisconnectedError(error)) {
    result.status = "disconnected";
    result.detail = std::string(detail_prefix) + ": no camera is available (" + FormatError(error) + ")";
    return;
  }

  result.status = "error";
  result.detail = std::string(detail_prefix) + ": " + FormatError(error);
}

bool IsBrowserRenderableCapturePath(const std::filesystem::path& path) {
  std::string extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return extension == ".jpg" || extension == ".jpeg" || extension == ".png" || extension == ".gif" ||
         extension == ".webp";
}

void RememberSavedCapture(CaptureResult& result, const std::filesystem::path& path) {
  const std::string saved_path = path.string();
  result.saved_paths.push_back(saved_path);

  if (result.saved_path.empty()) {
    result.saved_path = saved_path;
    return;
  }

  if (!IsBrowserRenderableCapturePath(result.saved_path) && IsBrowserRenderableCapturePath(path)) {
    result.saved_path = saved_path;
  }
}

template <typename ResultT>
void AddDiagnostic(ResultT& result,
                   std::string step,
                   std::string detail,
                   EdsError error = EDS_ERR_OK) {
  BridgeDiagnostic diagnostic;
  diagnostic.step = std::move(step);
  diagnostic.detail = std::move(detail);
  diagnostic.error_code = error;
  result.diagnostics.push_back(diagnostic);
  if (g_diagnostic_callback != nullptr && *g_diagnostic_callback) {
    (*g_diagnostic_callback)(diagnostic);
  }
}

template <typename ResultT>
void NoteLiveViewSessionReset(ResultT& result) {
  AddDiagnostic(result, "LiveView", "resetting stale live view session after fatal failure");
  if (!result.detail.empty()) {
    result.detail += " (live view session reset)";
  }
}

class SdkLifetime {
 public:
  ~SdkLifetime() {
    if (!initialized_) {
      return;
    }

    std::lock_guard<std::mutex> lock(g_sdk_mutex);
    if (g_sdk_ref_count > 0) {
      --g_sdk_ref_count;
    }
    if (g_sdk_ref_count == 0) {
      EdsTerminateSDK();
    }
  }

  void MarkInitialized() { initialized_ = true; }
  void ReleaseOwnership() { initialized_ = false; }

 private:
  bool initialized_ = false;
};

void ReleaseSdkReference() {
  std::lock_guard<std::mutex> lock(g_sdk_mutex);
  if (g_sdk_ref_count > 0) {
    --g_sdk_ref_count;
  }
  if (g_sdk_ref_count == 0) {
    EdsTerminateSDK();
  }
}

class SessionLifetime {
 public:
  explicit SessionLifetime(EdsCameraRef camera) : camera_(camera) {}

  ~SessionLifetime() {
    if (opened_) {
      EdsCloseSession(camera_);
    }
  }

  void MarkOpened() { opened_ = true; }

 private:
  EdsCameraRef camera_ = nullptr;
  bool opened_ = false;
};

struct CameraSelection {
  EdsCameraRef camera = nullptr;
  CameraInfo info;
  EdsUInt32 detected_count = 0;
};

EdsError EDSCALLBACK HandleCameraAdded(EdsVoid*) {
  g_camera_added.store(true);
  return EDS_ERR_OK;
}

EdsError EDSCALLBACK HandleObjectEvent(EdsObjectEvent event, EdsBaseRef ref, EdsVoid* context) {
  auto* state = static_cast<EventState*>(context);
  if (state == nullptr) {
    return EDS_ERR_OK;
  }

  if (event == kEdsObjectEvent_DirItemRequestTransfer ||
      event == kEdsObjectEvent_DirItemRequestTransferDT) {
    std::lock_guard<std::mutex> lock(state->mutex);
    if (ref != nullptr) {
      EdsRetain(ref);
      state->pending_transfers.push_back(static_cast<EdsDirectoryItemRef>(ref));
    }
  }

  return EDS_ERR_OK;
}

EdsError EDSCALLBACK HandleStateEvent(EdsStateEvent event, EdsUInt32 event_data, EdsVoid* context) {
  auto* state = static_cast<EventState*>(context);
  if (state == nullptr) {
    return EDS_ERR_OK;
  }

  std::lock_guard<std::mutex> lock(state->mutex);
  if (event == kEdsStateEvent_AfResult) {
    state->autofocus_result_received = true;
    state->autofocus_event_data = event_data;
  } else if (event == kEdsStateEvent_CaptureError) {
    state->capture_error_received = true;
    state->capture_error_event_data = event_data;
  } else if (event == kEdsStateEvent_InternalError) {
    state->internal_error_received = true;
    state->internal_error_event_data = event_data;
  } else if (event == kEdsStateEvent_WillSoonShutDown) {
    state->shutdown_warning_received = true;
    state->shutdown_seconds = event_data;
  }

  return EDS_ERR_OK;
}

#ifdef __APPLE__
void ProcessMacRunLoop(double seconds) {
  CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
}
#endif

void PumpLocalEvents(double seconds) {
#ifdef __APPLE__
  ProcessMacRunLoop(seconds);
#else
  std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
#endif
}

template <typename ResultT>
bool PumpSdkEvents(ResultT& result, double seconds) {
  const EdsError error = EdsGetEvent();
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsGetEvent", "failed while polling camera events", error);
    result.status = "error";
    result.detail = "failed while polling camera events: " + FormatError(error);
    return false;
  }

  PumpLocalEvents(seconds);
  return true;
}

template <typename ResultT>
bool MaybeExtendShutdownTimer(ResultT& result, EventState& state, EdsCameraRef camera) {
  EdsUInt32 shutdown_seconds = 0;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.shutdown_warning_received) {
      return true;
    }
    shutdown_seconds = state.shutdown_seconds;
    state.shutdown_warning_received = false;
  }

  AddDiagnostic(result,
                "kEdsStateEvent_WillSoonShutDown",
                "camera warned about shutdown in " + std::to_string(shutdown_seconds) + " second(s); extending timer");
  const EdsError error = EdsSendCommand(camera, kEdsCameraCommand_ExtendShutDownTimer, 0);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSendCommand", "failed to extend shutdown timer", error);
    result.status = "error";
    result.detail = "failed to extend shutdown timer: " + FormatError(error);
    return false;
  }

  AddDiagnostic(result, "EdsSendCommand", "extended camera shutdown timer");
  return true;
}

template <typename ResultT>
bool InitializeSdk(ResultT& result, SdkLifetime& sdk_lifetime) {
  {
    std::lock_guard<std::mutex> lock(g_sdk_mutex);
    if (g_sdk_ref_count == 0) {
      const EdsError error = EdsInitializeSDK();
      if (error != EDS_ERR_OK) {
        AddDiagnostic(result, "EdsInitializeSDK", "failed to initialize Canon EDSDK", error);
        result.status = "error";
        result.detail = "failed to initialize Canon EDSDK: " + FormatError(error);
        return false;
      }

      g_sdk_ref_count = 1;
      AddDiagnostic(result, "EdsInitializeSDK", "initialized Canon EDSDK");
    } else {
      ++g_sdk_ref_count;
      AddDiagnostic(result, "EdsInitializeSDK", "reused initialized Canon EDSDK");
    }
  }

  sdk_lifetime.MarkInitialized();

  g_camera_added.store(false);
  const EdsError camera_added_error = EdsSetCameraAddedHandler(HandleCameraAdded, nullptr);
  if (camera_added_error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "failed to register camera-added callback", camera_added_error);
  } else {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "registered camera-added callback");
  }

  PumpLocalEvents(1.0);
  AddDiagnostic(result, "EventLoop", "processed local event loop for 1.0 second after SDK init");
  return true;
}

template <typename ResultT>
bool AcquirePersistentSdkReference(ResultT& result, bool& active_flag) {
  if (active_flag) {
    AddDiagnostic(result, "EdsInitializeSDK", "reused initialized Canon EDSDK");
    return true;
  }

  SdkLifetime sdk_lifetime;
  if (!InitializeSdk(result, sdk_lifetime)) {
    return false;
  }

  sdk_lifetime.ReleaseOwnership();
  active_flag = true;
  return true;
}

template <typename ResultT>
bool SelectCamera(ResultT& result,
                  int camera_index,
                  int discovery_seconds,
                  CameraSelection& selection) {
  const int max_attempts = std::max(discovery_seconds, 1);

  EdsCameraListRef camera_list = nullptr;
  EdsUInt32 count = 0;
  EdsError error = EDS_ERR_OK;

  for (int attempt = 1; attempt <= max_attempts; ++attempt) {
    ReleaseRef(camera_list);
    count = 0;

    error = EdsGetCameraList(&camera_list);
    if (error != EDS_ERR_OK) {
      AddDiagnostic(result,
                    "EdsGetCameraList",
                    "attempt " + std::to_string(attempt) + " failed to query camera list",
                    error);
      result.status = "error";
      result.detail = "failed to query camera list: " + FormatError(error);
      return false;
    }
    AddDiagnostic(result,
                  "EdsGetCameraList",
                  "attempt " + std::to_string(attempt) + " acquired camera list");

    error = EdsGetChildCount(camera_list, &count);
    if (error != EDS_ERR_OK) {
      ReleaseRef(camera_list);
      AddDiagnostic(result,
                    "EdsGetChildCount",
                    "attempt " + std::to_string(attempt) + " failed to count connected cameras",
                    error);
      result.status = "error";
      result.detail = "failed to count connected cameras: " + FormatError(error);
      return false;
    }
    AddDiagnostic(result,
                  "EdsGetChildCount",
                  "attempt " + std::to_string(attempt) + " camera list count = " + std::to_string(count));

    if (count > 0) {
      break;
    }

    if (g_camera_added.exchange(false)) {
      AddDiagnostic(result,
                    "EdsCameraAddedHandler",
                    "camera-added callback fired before retry " + std::to_string(attempt + 1));
    }

    if (attempt < max_attempts && !PumpSdkEvents(result, 1.0)) {
      ReleaseRef(camera_list);
      return false;
    }
  }

  selection.detected_count = count;
  if (count == 0) {
    ReleaseRef(camera_list);
    result.ok = true;
    result.status = "disconnected";
    result.detail = "no cameras detected after " + std::to_string(max_attempts) + " enumeration attempts";
    return false;
  }

  if (camera_index < 0 || static_cast<EdsUInt32>(camera_index) >= count) {
    ReleaseRef(camera_list);
    result.status = "error";
    result.detail = "camera index " + std::to_string(camera_index) +
                    " is out of range for " + std::to_string(count) + " detected camera(s)";
    AddDiagnostic(result, "CameraSelection", "requested camera index is out of range");
    return false;
  }

  error = EdsGetChildAtIndex(camera_list, camera_index, &selection.camera);
  ReleaseRef(camera_list);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result,
                  "EdsGetChildAtIndex",
                  "failed to access camera at index " + std::to_string(camera_index),
                  error);
    SetCameraOperationError(
        result, "failed to access camera at index " + std::to_string(camera_index), error);
    return false;
  }
  AddDiagnostic(result, "EdsGetChildAtIndex", "opened camera ref at index " + std::to_string(camera_index));

  EdsDeviceInfo device_info {};
  error = EdsGetDeviceInfo(selection.camera, &device_info);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result,
                  "EdsGetDeviceInfo",
                  "failed to read device info for camera index " + std::to_string(camera_index),
                  error);
    SetCameraOperationError(
        result, "failed to read device info for camera index " + std::to_string(camera_index), error);
    return false;
  }

  selection.info.device_description = device_info.szDeviceDescription;
  selection.info.port_name = device_info.szPortName;
  selection.info.device_sub_type = device_info.deviceSubType;
  AddDiagnostic(result,
                "EdsGetDeviceInfo",
                "camera[" + std::to_string(camera_index) + "] " + selection.info.device_description +
                    " via " + selection.info.port_name);

  return true;
}

template <typename ResultT>
bool RegisterCaptureHandlers(ResultT& result, EventState& state, EdsCameraRef camera) {
  EdsError error = EdsSetObjectEventHandler(camera, kEdsObjectEvent_All, HandleObjectEvent, &state);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetObjectEventHandler", "failed to register object event handler", error);
    SetCameraOperationError(result, "failed to register object event handler", error);
    return false;
  }
  AddDiagnostic(result, "EdsSetObjectEventHandler", "registered object event handler");

  error = EdsSetCameraStateEventHandler(camera, kEdsStateEvent_All, HandleStateEvent, &state);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCameraStateEventHandler", "failed to register state event handler", error);
    SetCameraOperationError(result, "failed to register state event handler", error);
    return false;
  }
  AddDiagnostic(result, "EdsSetCameraStateEventHandler", "registered state event handler");
  return true;
}

template <typename ResultT>
bool OpenSession(ResultT& result, EdsCameraRef camera, SessionLifetime& session_lifetime) {
  AddDiagnostic(result, "EdsOpenSession", "opening camera session");
  const auto started_at = Clock::now();
  const EdsError error = EdsOpenSession(camera);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsOpenSession", "failed to open camera session", error);
    SetCameraOperationError(result, "failed to open camera session", error);
    return false;
  }

  session_lifetime.MarkOpened();
  AddDiagnostic(
      result, "EdsOpenSession", "opened camera session in " + FormatElapsed(Clock::now() - started_at));
  return true;
}

template <typename ResultT>
bool ConfigureHostSave(ResultT& result,
                       EdsCameraRef camera,
                       const std::filesystem::path& output_directory) {
  const EdsUInt32 save_to = kEdsSaveTo_Host;
  EdsError error = EdsSetPropertyData(camera, kEdsPropID_SaveTo, 0, sizeof(save_to), &save_to);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetPropertyData", "failed to set save destination to host", error);
    SetCameraOperationError(result, "failed to set save destination to host", error);
    return false;
  }
  AddDiagnostic(result, "EdsSetPropertyData", "set save destination to host");

  constexpr EdsInt32 bytes_per_sector = 4096;
  EdsInt32 number_of_free_clusters = 32768;
  std::error_code fs_error;
  const auto space_info = std::filesystem::space(output_directory, fs_error);
  if (!fs_error) {
    const auto available_clusters = space_info.available / static_cast<std::uintmax_t>(bytes_per_sector);
    const auto capped_clusters = std::min<std::uintmax_t>(
        available_clusters, static_cast<std::uintmax_t>(std::numeric_limits<EdsInt32>::max()));
    number_of_free_clusters = static_cast<EdsInt32>(std::max<std::uintmax_t>(capped_clusters, 1));
  } else {
    AddDiagnostic(result,
                  "Filesystem",
                  "failed to inspect host free space; using conservative default capacity for host-save mode");
  }

  const EdsCapacity capacity {number_of_free_clusters, bytes_per_sector, true};
  error = EdsSetCapacity(camera, capacity);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCapacity", "failed to report host capacity to camera", error);
    SetCameraOperationError(result, "failed to report host capacity to camera", error);
    return false;
  }

  AddDiagnostic(result,
                "EdsSetCapacity",
                "reported host capacity with " + std::to_string(number_of_free_clusters) + " free cluster(s)");
  return true;
}

template <typename ResultT>
bool TriggerAutofocus(ResultT& result,
                      EventState& state,
                      EdsCameraRef camera,
                      int timeout_seconds,
                      bool allow_capture_on_failure) {
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    state.autofocus_result_received = false;
    state.autofocus_event_data = 0;
  }

  AddDiagnostic(result, "Autofocus", "sending shutter half-press command");
  const auto command_started_at = Clock::now();
  EdsError error = EdsSendCommand(
      camera, kEdsCameraCommand_PressShutterButton, kEdsCameraCommand_ShutterButton_Halfway);
  if (error != EDS_ERR_OK) {
    if (error == EDS_ERR_TAKE_PICTURE_AF_NG && allow_capture_on_failure) {
      AddDiagnostic(result,
                    "EdsSendCommand",
                    "camera rejected remote autofocus with AF_NG; continuing to capture because autofocus fallback is enabled",
                    error);
      return true;
    }
    AddDiagnostic(result, "EdsSendCommand", "failed to trigger autofocus with shutter half-press", error);
    SetCameraOperationError(result, "failed to trigger autofocus", error);
    return false;
  }
  AddDiagnostic(result,
                "EdsSendCommand",
                "triggered autofocus with shutter half-press in " +
                    FormatElapsed(Clock::now() - command_started_at));

  const auto deadline = Clock::now() + std::chrono::seconds(std::max(timeout_seconds, 1));
  auto next_progress_report = Clock::now() + std::chrono::seconds(1);
  AddDiagnostic(result,
                "Autofocus",
                "waiting up to " + std::to_string(std::max(timeout_seconds, 1)) +
                    " second(s) for autofocus result");
  while (Clock::now() < deadline) {
    if (!PumpSdkEvents(result, 0.1)) {
      EdsSendCommand(camera, kEdsCameraCommand_PressShutterButton, kEdsCameraCommand_ShutterButton_OFF);
      return false;
    }
    if (!MaybeExtendShutdownTimer(result, state, camera)) {
      EdsSendCommand(camera, kEdsCameraCommand_PressShutterButton, kEdsCameraCommand_ShutterButton_OFF);
      return false;
    }

    bool autofocus_result_received = false;
    EdsUInt32 autofocus_event_data = 0;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      autofocus_result_received = state.autofocus_result_received;
      autofocus_event_data = state.autofocus_event_data;
    }

    if (autofocus_result_received) {
      AddDiagnostic(result,
                    "kEdsStateEvent_AfResult",
                    "camera reported autofocus event data = " + std::to_string(autofocus_event_data));
      break;
    }

    if (Clock::now() >= next_progress_report) {
      AddDiagnostic(result, "Autofocus", "still waiting for autofocus result event");
      next_progress_report += std::chrono::seconds(1);
    }
  }

  AddDiagnostic(result, "Autofocus", "releasing shutter half-press");
  const auto release_started_at = Clock::now();
  error = EdsSendCommand(camera, kEdsCameraCommand_PressShutterButton, kEdsCameraCommand_ShutterButton_OFF);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSendCommand", "failed to release shutter button after autofocus", error);
    SetCameraOperationError(result, "failed to release shutter button after autofocus", error);
    return false;
  }
  AddDiagnostic(result,
                "EdsSendCommand",
                "released shutter button after autofocus in " +
                    FormatElapsed(Clock::now() - release_started_at));

  bool autofocus_result_received = false;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    autofocus_result_received = state.autofocus_result_received;
  }

  if (!autofocus_result_received) {
    AddDiagnostic(result,
                  "Autofocus",
                  "no autofocus result event arrived before timeout; continuing because the camera accepted the half-press command");
  }

  return true;
}

template <typename ResultT>
bool WaitForTransferRequest(ResultT& result,
                            EventState& state,
                            EdsCameraRef camera,
                            int timeout_seconds,
                            EdsDirectoryItemRef& directory_item) {
  const auto deadline = Clock::now() + std::chrono::seconds(std::max(timeout_seconds, 1));
  auto next_progress_report = Clock::now() + std::chrono::seconds(1);
  AddDiagnostic(result,
                "Capture",
                "waiting up to " + std::to_string(std::max(timeout_seconds, 1)) +
                    " second(s) for captured file transfer request");
  while (Clock::now() < deadline) {
    if (!PumpSdkEvents(result, 0.1)) {
      return false;
    }
    if (!MaybeExtendShutdownTimer(result, state, camera)) {
      return false;
    }

    {
      std::lock_guard<std::mutex> lock(state.mutex);
      if (!state.pending_transfers.empty()) {
        directory_item = state.pending_transfers.front();
        state.pending_transfers.erase(state.pending_transfers.begin());
        AddDiagnostic(result, "kEdsObjectEvent_DirItemRequestTransfer", "received transfer request for captured file");
        return true;
      }

      if (state.capture_error_received) {
        result.status = "error";
        result.detail = "camera reported capture error event data = " +
                        std::to_string(state.capture_error_event_data);
        AddDiagnostic(result,
                      "kEdsStateEvent_CaptureError",
                      "camera reported capture error event data = " +
                          std::to_string(state.capture_error_event_data));
        return false;
      }

      if (state.internal_error_received) {
        result.status = "error";
        result.detail = "camera reported internal error event data = " +
                        std::to_string(state.internal_error_event_data);
        AddDiagnostic(result,
                      "kEdsStateEvent_InternalError",
                      "camera reported internal error event data = " +
                          std::to_string(state.internal_error_event_data));
        return false;
      }
    }

    if (Clock::now() >= next_progress_report) {
      AddDiagnostic(result, "Capture", "still waiting for captured file transfer request");
      next_progress_report += std::chrono::seconds(1);
    }
  }

  result.status = "error";
  result.detail = "timed out waiting for captured file transfer request";
  AddDiagnostic(result, "Capture", "timed out waiting for captured file transfer request");
  return false;
}

std::vector<EdsDirectoryItemRef> TakePendingTransfers(EventState& state) {
  std::lock_guard<std::mutex> lock(state.mutex);
  std::vector<EdsDirectoryItemRef> transfers;
  transfers.swap(state.pending_transfers);
  return transfers;
}

std::filesystem::path MakeUniqueDestination(const std::filesystem::path& output_directory,
                                            const std::string& filename) {
  const std::filesystem::path requested = output_directory / filename;
  if (!std::filesystem::exists(requested)) {
    return requested;
  }

  const std::string stem = requested.stem().string();
  const std::string extension = requested.extension().string();
  for (int suffix = 1; suffix <= 9999; ++suffix) {
    const auto candidate = output_directory / (stem + "-" + std::to_string(suffix) + extension);
    if (!std::filesystem::exists(candidate)) {
      return candidate;
    }
  }

  return output_directory / (stem + "-overflow" + extension);
}

bool DownloadDirectoryItem(CaptureResult& result,
                           EdsDirectoryItemRef directory_item,
                           const std::filesystem::path& output_directory) {
  EdsDirectoryItemInfo item_info {};
  EdsError error = EdsGetDirectoryItemInfo(directory_item, &item_info);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsGetDirectoryItemInfo", "failed to inspect captured directory item", error);
    result.status = "error";
    result.detail = "failed to inspect captured directory item: " + FormatError(error);
    return false;
  }

  const std::string filename = item_info.szFileName[0] != '\0' ? item_info.szFileName : "capture.bin";
  const auto destination = MakeUniqueDestination(output_directory, filename);

  EdsStreamRef stream = nullptr;
  error = EdsCreateFileStream(destination.string().c_str(),
                              kEdsFileCreateDisposition_CreateAlways,
                              kEdsAccess_ReadWrite,
                              &stream);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsCreateFileStream", "failed to create host output stream", error);
    result.status = "error";
    result.detail = "failed to create host output stream: " + FormatError(error);
    return false;
  }
  AddDiagnostic(result, "EdsCreateFileStream", "created output stream at " + destination.string());

  error = EdsDownload(directory_item, item_info.size, stream);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsDownload", "failed to download captured file to host", error);
    EdsDownloadCancel(directory_item);
    ReleaseRef(stream);
    std::error_code remove_error;
    std::filesystem::remove(destination, remove_error);
    result.status = "error";
    result.detail = "failed to download captured file to host: " + FormatError(error);
    return false;
  }
  AddDiagnostic(result,
                "EdsDownload",
                "downloaded " + filename + " (" + std::to_string(item_info.size) + " bytes) to host");

  error = EdsDownloadComplete(directory_item);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsDownloadComplete", "failed to finalize captured file download", error);
    ReleaseRef(stream);
    result.status = "error";
    result.detail = "failed to finalize captured file download: " + FormatError(error);
    return false;
  }
  AddDiagnostic(result, "EdsDownloadComplete", "finalized captured file download");

  ReleaseRef(stream);
  RememberSavedCapture(result, destination);
  return true;
}

bool DownloadAllTransferredItems(CaptureResult& result,
                                 EventState& state,
                                 EdsCameraRef camera,
                                 int timeout_seconds,
                                 const std::filesystem::path& output_directory) {
  EdsDirectoryItemRef directory_item = nullptr;
  if (!WaitForTransferRequest(result, state, camera, timeout_seconds, directory_item)) {
    return false;
  }

  {
    RefLifetime<EdsDirectoryItemRef> directory_item_lifetime(directory_item);
    if (!DownloadDirectoryItem(result, directory_item, output_directory)) {
      return false;
    }
  }

  auto additional_transfer_deadline = Clock::now() + std::chrono::milliseconds(1200);
  while (Clock::now() < additional_transfer_deadline) {
    if (!PumpSdkEvents(result, 0.1)) {
      return false;
    }
    if (!MaybeExtendShutdownTimer(result, state, camera)) {
      return false;
    }

    auto pending_transfers = TakePendingTransfers(state);
    if (pending_transfers.empty()) {
      continue;
    }

    AddDiagnostic(result,
                  "kEdsObjectEvent_DirItemRequestTransfer",
                  "received " + std::to_string(pending_transfers.size()) +
                      " additional transfer request(s) for the same capture");

    for (auto& pending_transfer : pending_transfers) {
      RefLifetime<EdsDirectoryItemRef> pending_transfer_lifetime(pending_transfer);
      if (!DownloadDirectoryItem(result, pending_transfer, output_directory)) {
        return false;
      }
    }

    additional_transfer_deadline = Clock::now() + std::chrono::milliseconds(1200);
  }

  if (result.saved_paths.size() > 1) {
    AddDiagnostic(result,
                  "Capture",
                  "downloaded " + std::to_string(result.saved_paths.size()) +
                      " file(s) for the same capture; preferred preview path is " + result.saved_path);
  }

  return true;
}

template <typename ResultT>
bool PrepareOutputDirectory(ResultT& result,
                            const std::string& requested_output_directory,
                            std::filesystem::path& output_directory) {
  if (requested_output_directory.empty()) {
    result.status = "error";
    result.detail = "output directory is required for capture";
    AddDiagnostic(result, "CaptureRequest", "missing output directory");
    return false;
  }

  output_directory = requested_output_directory;
  std::error_code fs_error;
  std::filesystem::create_directories(output_directory, fs_error);
  if (fs_error) {
    result.status = "error";
    result.detail = "failed to create output directory " + output_directory.string() + ": " + fs_error.message();
    AddDiagnostic(result, "Filesystem", "failed to create output directory");
    return false;
  }

  output_directory = std::filesystem::absolute(output_directory, fs_error);
  if (fs_error) {
    result.status = "error";
    result.detail = "failed to resolve output directory " + requested_output_directory + ": " + fs_error.message();
    AddDiagnostic(result, "Filesystem", "failed to resolve output directory");
    return false;
  }

  AddDiagnostic(result, "Filesystem", "capture output directory is " + output_directory.string());
  return true;
}

void ResetEventState(EventState& state) {
  std::lock_guard<std::mutex> lock(state.mutex);
  for (auto& transfer : state.pending_transfers) {
    ReleaseRef(transfer);
  }
  state.pending_transfers.clear();
  state.autofocus_result_received = false;
  state.autofocus_event_data = 0;
  state.capture_error_received = false;
  state.capture_error_event_data = 0;
  state.internal_error_received = false;
  state.internal_error_event_data = 0;
  state.shutdown_warning_received = false;
  state.shutdown_seconds = 0;
}

template <typename ResultT>
bool EnableLiveView(ResultT& result,
                    EventState& state,
                    EdsCameraRef camera,
                    EdsUInt32& original_output_device) {
  original_output_device = 0;
  EdsError error = EdsGetPropertyData(
      camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(original_output_device), &original_output_device);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsGetPropertyData", "failed to read EVF output device", error);
    SetCameraOperationError(result, "failed to read EVF output device", error);
    return false;
  }

  AddDiagnostic(result,
                "EdsGetPropertyData",
                "current EVF output device flags = " + std::to_string(original_output_device));

  const EdsUInt32 enabled_output_device = original_output_device | kEdsEvfOutputDevice_PC;
  error = EdsSetPropertyData(
      camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(enabled_output_device), &enabled_output_device);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetPropertyData", "failed to route EVF output to host PC", error);
    SetCameraOperationError(result, "failed to route EVF output to host PC", error);
    return false;
  }

  AddDiagnostic(result,
                "EdsSetPropertyData",
                "enabled EVF output to host PC with flags = " + std::to_string(enabled_output_device));

  if (!PumpSdkEvents(result, 0.25)) {
    return false;
  }
  return MaybeExtendShutdownTimer(result, state, camera);
}

template <typename ResultT>
bool EnableLiveViewWithOutputDevice(ResultT& result,
                                    EventState& state,
                                    EdsCameraRef camera,
                                    EdsUInt32 original_output_device) {
  const EdsUInt32 enabled_output_device = original_output_device | kEdsEvfOutputDevice_PC;
  const EdsError error = EdsSetPropertyData(
      camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(enabled_output_device), &enabled_output_device);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetPropertyData", "failed to re-enable EVF output to host PC", error);
    SetCameraOperationError(result, "failed to re-enable EVF output to host PC", error);
    return false;
  }

  AddDiagnostic(result,
                "EdsSetPropertyData",
                "re-enabled EVF output to host PC with flags = " + std::to_string(enabled_output_device));

  if (!PumpSdkEvents(result, 0.25)) {
    return false;
  }
  return MaybeExtendShutdownTimer(result, state, camera);
}

template <typename ResultT>
bool DisableLiveView(ResultT& result,
                     EdsCameraRef camera,
                     EdsUInt32 original_output_device,
                     bool has_original_output_device) {
  if (camera == nullptr || !has_original_output_device) {
    return true;
  }

  const EdsError error = EdsSetPropertyData(
      camera, kEdsPropID_Evf_OutputDevice, 0, sizeof(original_output_device), &original_output_device);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetPropertyData", "failed to restore EVF output device", error);
    SetCameraOperationError(result, "failed to restore EVF output device", error);
    return false;
  }

  AddDiagnostic(result,
                "EdsSetPropertyData",
                "restored EVF output device flags = " + std::to_string(original_output_device));
  return true;
}

template <typename ResultT>
bool DownloadLiveViewFrame(ResultT& result,
                           EventState& state,
                           EdsCameraRef camera,
                           const CameraInfo& camera_info,
                           std::vector<std::uint8_t>& jpeg_bytes) {
  if (!PumpSdkEvents(result, 0.01)) {
    return false;
  }
  if (!MaybeExtendShutdownTimer(result, state, camera)) {
    return false;
  }

  constexpr EdsUInt32 kInitialBufferSize = 2 * 1024 * 1024;
  EdsStreamRef stream = nullptr;
  EdsEvfImageRef evf_image = nullptr;

  EdsError error = EdsCreateMemoryStream(kInitialBufferSize, &stream);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsCreateMemoryStream", "failed to allocate EVF memory stream", error);
    result.status = "error";
    result.detail = "failed to allocate EVF memory stream: " + FormatError(error);
    return false;
  }
  RefLifetime<EdsStreamRef> stream_lifetime(stream);

  error = EdsCreateEvfImageRef(stream, &evf_image);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsCreateEvfImageRef", "failed to create EVF image ref", error);
    result.status = "error";
    result.detail = "failed to create EVF image ref: " + FormatError(error);
    return false;
  }
  RefLifetime<EdsEvfImageRef> evf_image_lifetime(evf_image);

  const auto download_started_at = Clock::now();
  error = EdsDownloadEvfImage(camera, evf_image);
  if (error == EDS_ERR_OBJECT_NOTREADY || error == EDS_ERR_DEVICE_BUSY) {
    AddDiagnostic(result, "EdsDownloadEvfImage", "live view frame not ready yet", error);
    result.status = "warming_up";
    result.detail = "live view frame not ready yet";
    result.recovery_action = "retry_frame";
    result.camera = camera_info;
    return false;
  }
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsDownloadEvfImage", "failed to download EVF frame", error);
    result.status = "error";
    result.detail = "failed to download EVF frame: " + FormatError(error);
    return false;
  }
  AddDiagnostic(result,
                "EdsDownloadEvfImage",
                "downloaded EVF frame in " + FormatElapsed(Clock::now() - download_started_at));

  EdsUInt64 length = 0;
  error = EdsGetLength(stream, &length);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsGetLength", "failed to read EVF stream length", error);
    result.status = "error";
    result.detail = "failed to read EVF stream length: " + FormatError(error);
    return false;
  }

  EdsVoid* pointer = nullptr;
  error = EdsGetPointer(stream, &pointer);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsGetPointer", "failed to read EVF stream pointer", error);
    result.status = "error";
    result.detail = "failed to read EVF stream pointer: " + FormatError(error);
    return false;
  }

  if (pointer == nullptr || length == 0) {
    AddDiagnostic(result, "LiveView", "EVF frame stream was empty");
    result.status = "error";
    result.detail = "downloaded EVF frame was empty";
    return false;
  }

  const auto* bytes = static_cast<const std::uint8_t*>(pointer);
  jpeg_bytes.assign(bytes, bytes + static_cast<std::size_t>(length));
  result.camera = camera_info;
  AddDiagnostic(result, "LiveView", "copied " + std::to_string(length) + " EVF JPEG bytes");
  return true;
}

}  // namespace

DetectionResult EdsdkBridge::probe(bool watch_for_camera, int watch_seconds) const {
  DetectionResult result;
  SdkLifetime sdk_lifetime;

  if (!InitializeSdk(result, sdk_lifetime)) {
    return result;
  }

  CameraSelection selection;
  const bool camera_found = SelectCamera(
      result, 0, watch_for_camera && watch_seconds > 0 ? watch_seconds : 5, selection);
  RefLifetime<EdsCameraRef> camera_lifetime(selection.camera);

  if (camera_found) {
    result.ok = true;
    result.status = "connected";
    result.detail = "detected " + std::to_string(selection.detected_count) + " camera(s)";
    result.cameras.push_back(selection.info);
  } else if (selection.detected_count == 0) {
    return result;
  } else {
    return result;
  }
  return result;
}

EdsdkSdkKeepAlive::EdsdkSdkKeepAlive() = default;

EdsdkSdkKeepAlive::~EdsdkSdkKeepAlive() {
  if (!active_) {
    return;
  }

  ReleaseSdkReference();
}

SdkSessionResult EdsdkSdkKeepAlive::start() {
  SdkSessionResult result;
  if (active_) {
    result.ok = true;
    result.status = "sdk_ready";
    result.detail = "Canon EDSDK keepalive is already active";
    return result;
  }

  if (!AcquirePersistentSdkReference(result, active_)) {
    return result;
  }

  result.ok = true;
  result.status = "sdk_ready";
  result.detail = "Canon EDSDK keepalive is active";
  return result;
}

FocusResult EdsdkBridge::focus_camera(const FocusRequest& request) const {
  FocusResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);

  SdkLifetime sdk_lifetime;
  if (!InitializeSdk(result, sdk_lifetime)) {
    return result;
  }

  CameraSelection selection;
  if (!SelectCamera(result, request.camera_index, request.camera_discovery_seconds, selection)) {
    if (selection.detected_count == 0) {
      result.ok = false;
      result.status = "disconnected";
      result.detail = "cannot focus without a detected camera";
      AddDiagnostic(result, "Autofocus", "focus aborted because no camera was detected");
    }
    return result;
  }

  RefLifetime<EdsCameraRef> camera_lifetime(selection.camera);
  result.camera = selection.info;
  EventState event_state;

  if (!RegisterCaptureHandlers(result, event_state, selection.camera)) {
    return result;
  }

  SessionLifetime session_lifetime(selection.camera);
  if (!OpenSession(result, selection.camera, session_lifetime)) {
    return result;
  }

  if (!TriggerAutofocus(
          result, event_state, selection.camera, request.autofocus_timeout_seconds, false)) {
    return result;
  }

  result.ok = true;
  result.status = "focused";
  result.detail = "completed autofocus for " + result.camera.device_description;
  return result;
}

CaptureResult EdsdkBridge::capture_photo(const CaptureRequest& request) const {
  CaptureResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);

  std::filesystem::path output_directory = request.output_directory;
  if (!PrepareOutputDirectory(result, request.output_directory, output_directory)) {
    return result;
  }

  SdkLifetime sdk_lifetime;
  if (!InitializeSdk(result, sdk_lifetime)) {
    return result;
  }

  CameraSelection selection;
  if (!SelectCamera(result, request.camera_index, request.camera_discovery_seconds, selection)) {
    if (selection.detected_count == 0) {
      result.ok = false;
      result.status = "disconnected";
      result.detail = "cannot capture without a detected camera";
      AddDiagnostic(result, "Capture", "capture aborted because no camera was detected");
    }
    return result;
  }

  RefLifetime<EdsCameraRef> camera_lifetime(selection.camera);
  result.camera = selection.info;
  EventState event_state;

  if (!RegisterCaptureHandlers(result, event_state, selection.camera)) {
    return result;
  }

  SessionLifetime session_lifetime(selection.camera);
  if (!OpenSession(result, selection.camera, session_lifetime)) {
    return result;
  }

  if (!ConfigureHostSave(result, selection.camera, output_directory)) {
    return result;
  }

  if (request.autofocus &&
      !TriggerAutofocus(result,
                        event_state,
                        selection.camera,
                        request.autofocus_timeout_seconds,
                        request.allow_capture_on_autofocus_failure)) {
    return result;
  }

  AddDiagnostic(result, "Capture", "sending still capture command");
  const auto take_picture_started_at = Clock::now();
  const EdsError capture_error =
      EdsSendCommand(selection.camera, kEdsCameraCommand_TakePicture, 0);
  if (capture_error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSendCommand", "failed to trigger still capture", capture_error);
    SetCameraOperationError(result, "failed to trigger still capture", capture_error);
    return result;
  }
  AddDiagnostic(result,
                "EdsSendCommand",
                "triggered still capture in " +
                    FormatElapsed(Clock::now() - take_picture_started_at));

  if (!DownloadAllTransferredItems(
          result, event_state, selection.camera, request.capture_timeout_seconds, output_directory)) {
    return result;
  }

  result.ok = true;
  result.status = "captured";
  result.detail = "captured photo to " + result.saved_path;
  return result;
}

EdsdkLiveViewSession::EdsdkLiveViewSession() : impl_(std::make_unique<Impl>()) {}

EdsdkLiveViewSession::~EdsdkLiveViewSession() {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  destroy_session_locked();
}

LiveViewStartResult EdsdkLiveViewSession::start(const LiveViewStartRequest& request) {
  LiveViewStartResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);
  std::lock_guard<std::mutex> lock(impl_->mutex);

  if (impl_->live_view_enabled) {
    result.ok = true;
    result.status = "live_view_active";
    result.detail = "live view is already active";
    result.camera = impl_->camera_info;
    AddDiagnostic(result, "LiveView", "reused existing live view session");
    return result;
  }

  destroy_session_locked();

  if (!AcquirePersistentSdkReference(result, impl_->sdk_initialized)) {
    return result;
  }

  g_camera_added.store(false);
  const EdsError camera_added_error = EdsSetCameraAddedHandler(HandleCameraAdded, nullptr);
  if (camera_added_error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "failed to register camera-added callback", camera_added_error);
  } else {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "registered camera-added callback");
  }

  PumpLocalEvents(1.0);
  AddDiagnostic(result, "EventLoop", "processed local event loop for 1.0 second after live view SDK init");

  CameraSelection selection;
  if (!SelectCamera(result, request.camera_index, request.camera_discovery_seconds, selection)) {
    if (selection.detected_count == 0) {
      result.status = "disconnected";
      result.detail = "cannot start live view without a detected camera";
      AddDiagnostic(result, "LiveView", "live view start aborted because no camera was detected");
    }
    destroy_session_locked();
    return result;
  }

  impl_->camera = selection.camera;
  selection.camera = nullptr;
  impl_->camera_info = selection.info;
  impl_->camera_index = request.camera_index;
  impl_->camera_discovery_seconds = request.camera_discovery_seconds;
  result.camera = impl_->camera_info;

  if (!RegisterCaptureHandlers(result, impl_->event_state, impl_->camera)) {
    destroy_session_locked();
    return result;
  }
  impl_->handlers_registered = true;

  AddDiagnostic(result, "EdsOpenSession", "opening live view camera session");
  const auto session_started_at = Clock::now();
  const EdsError open_error = EdsOpenSession(impl_->camera);
  if (open_error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsOpenSession", "failed to open live view camera session", open_error);
    SetCameraOperationError(result, "failed to open live view camera session", open_error);
    destroy_session_locked();
    return result;
  }
  impl_->session_open = true;
  AddDiagnostic(result,
                "EdsOpenSession",
                "opened live view camera session in " + FormatElapsed(Clock::now() - session_started_at));

  if (!EnableLiveView(result, impl_->event_state, impl_->camera, impl_->original_output_device)) {
    destroy_session_locked();
    return result;
  }

  impl_->has_original_output_device = true;
  impl_->live_view_enabled = true;
  impl_->inactive_reason = "inactive";
  impl_->inactive_detail = "live view session is inactive";
  result.ok = true;
  result.status = "live_view_active";
  result.detail = "live view started for " + impl_->camera_info.device_description;
  return result;
}

LiveViewFrameResult EdsdkLiveViewSession::download_frame() {
  LiveViewFrameResult result;
  std::lock_guard<std::mutex> lock(impl_->mutex);

  if (!impl_->live_view_enabled || impl_->camera == nullptr) {
    result.status = "inactive";
    result.detail = impl_->inactive_detail;
    result.recovery_action = LiveViewRecoveryActionForInactiveReason(impl_->inactive_reason);
    AddDiagnostic(result, "LiveView", "frame request rejected because live view is inactive");
    return result;
  }

  const bool downloaded = DownloadLiveViewFrame(
      result, impl_->event_state, impl_->camera, impl_->camera_info, result.jpeg_bytes);
  if (!downloaded) {
    if (IsFatalLiveViewFailureStatus(result.status)) {
      NoteLiveViewSessionReset(result);
      result.recovery_action = "restart_live_view";
      impl_->inactive_reason = "session_reset";
      impl_->inactive_detail = result.detail;
      destroy_session_locked();
    }
    return result;
  }

  result.ok = true;
  result.status = "live_view_frame";
  result.detail = "downloaded live view frame";
  result.recovery_action.clear();
  return result;
}

FocusResult EdsdkLiveViewSession::focus_camera(const FocusRequest& request) {
  FocusResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);
  std::lock_guard<std::mutex> lock(impl_->mutex);

  if (!impl_->live_view_enabled || impl_->camera == nullptr) {
    result.status = "inactive";
    result.detail = impl_->inactive_detail;
    result.recovery_action = LiveViewRecoveryActionForInactiveReason(impl_->inactive_reason);
    AddDiagnostic(result, "LiveView", "focus request rejected because live view is inactive");
    return result;
  }

  result.camera = impl_->camera_info;
  ResetEventState(impl_->event_state);
  if (!TriggerAutofocus(
          result, impl_->event_state, impl_->camera, request.autofocus_timeout_seconds, false)) {
    if (IsFatalLiveViewFailureStatus(result.status)) {
      NoteLiveViewSessionReset(result);
      result.recovery_action = "restart_live_view";
      impl_->inactive_reason = "session_reset";
      impl_->inactive_detail = result.detail;
      destroy_session_locked();
    }
    return result;
  }

  result.ok = true;
  result.status = "focused";
  result.detail = "completed autofocus for " + result.camera.device_description;
  result.recovery_action.clear();
  return result;
}

CaptureResult EdsdkLiveViewSession::capture_photo(const CaptureRequest& request) {
  CaptureResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);
  std::lock_guard<std::mutex> lock(impl_->mutex);

  if (!impl_->live_view_enabled || impl_->camera == nullptr) {
    result.status = "inactive";
    result.detail = impl_->inactive_detail;
    result.recovery_action = LiveViewRecoveryActionForInactiveReason(impl_->inactive_reason);
    AddDiagnostic(result, "LiveView", "capture request rejected because live view is inactive");
    return result;
  }

  std::filesystem::path output_directory = request.output_directory;
  if (!PrepareOutputDirectory(result, request.output_directory, output_directory)) {
    return result;
  }

  result.camera = impl_->camera_info;
  ResetEventState(impl_->event_state);

  if (!DisableLiveView(result, impl_->camera, impl_->original_output_device, impl_->has_original_output_device)) {
    if (IsFatalLiveViewFailureStatus(result.status)) {
      NoteLiveViewSessionReset(result);
      result.recovery_action = "restart_live_view";
      impl_->inactive_reason = "session_reset";
      impl_->inactive_detail = result.detail;
      destroy_session_locked();
    }
    return result;
  }
  impl_->live_view_enabled = false;

  bool should_resume_live_view = true;

  if (!ConfigureHostSave(result, impl_->camera, output_directory)) {
    should_resume_live_view = impl_->has_original_output_device;
  } else if (request.autofocus &&
             !TriggerAutofocus(result,
                               impl_->event_state,
                               impl_->camera,
                               request.autofocus_timeout_seconds,
                               request.allow_capture_on_autofocus_failure)) {
    should_resume_live_view = impl_->has_original_output_device;
  } else {
    AddDiagnostic(result, "Capture", "sending still capture command from active live view session");
    const auto take_picture_started_at = Clock::now();
    const EdsError capture_error = EdsSendCommand(impl_->camera, kEdsCameraCommand_TakePicture, 0);
    if (capture_error != EDS_ERR_OK) {
      AddDiagnostic(result, "EdsSendCommand", "failed to trigger still capture from live view session", capture_error);
      SetCameraOperationError(result, "failed to trigger still capture from live view session", capture_error);
    } else {
      AddDiagnostic(result,
                    "EdsSendCommand",
                    "triggered still capture from live view session in " +
                        FormatElapsed(Clock::now() - take_picture_started_at));

      if (DownloadAllTransferredItems(
              result, impl_->event_state, impl_->camera, request.capture_timeout_seconds, output_directory)) {
        result.ok = true;
        result.status = "captured";
        result.detail = "captured photo to " + result.saved_path;
      }
    }
  }

  ResetEventState(impl_->event_state);
  LiveViewStartResult resume_result;
  if (should_resume_live_view) {
    const bool resumed =
        EnableLiveViewWithOutputDevice(resume_result, impl_->event_state, impl_->camera, impl_->original_output_device);
    if (resumed) {
      impl_->live_view_enabled = true;
      AddDiagnostic(result, "LiveView", "resumed EVF output after still capture");
    } else {
      impl_->live_view_enabled = false;
      AddDiagnostic(result,
                    "LiveView",
                    "failed to resume EVF output after still capture: " + resume_result.detail);
      if (result.ok) {
        result.ok = false;
        result.status = "error";
        result.detail += " (live view resume failed: " + resume_result.detail + ")";
        result.recovery_action = "restart_live_view";
      } else if (result.detail.empty()) {
        result.detail = "live view resume failed: " + resume_result.detail;
        result.recovery_action = "restart_live_view";
      }
    }
  }

  if (!result.ok && IsFatalLiveViewFailureStatus(result.status)) {
    NoteLiveViewSessionReset(result);
    result.recovery_action = "restart_live_view";
    impl_->inactive_reason = "session_reset";
    impl_->inactive_detail = result.detail;
    destroy_session_locked();
  }

  if (result.ok) {
    result.recovery_action.clear();
  }
  return result;
}

LiveViewStopResult EdsdkLiveViewSession::stop() {
  LiveViewStopResult result;
  std::lock_guard<std::mutex> lock(impl_->mutex);

  if (!impl_->sdk_initialized) {
    result.ok = true;
    result.status = "live_view_stopped";
    result.detail = "live view was already stopped";
    AddDiagnostic(result, "LiveView", "live view stop requested while already inactive");
    return result;
  }

  DisableLiveView(result, impl_->camera, impl_->original_output_device, impl_->has_original_output_device);
  if (impl_->session_open && impl_->camera != nullptr) {
    const EdsError close_error = EdsCloseSession(impl_->camera);
    if (close_error != EDS_ERR_OK) {
      AddDiagnostic(result, "EdsCloseSession", "failed to close live view camera session", close_error);
      SetCameraOperationError(result, "failed to close live view camera session", close_error);
    } else {
      AddDiagnostic(result, "EdsCloseSession", "closed live view camera session");
    }
  }

  destroy_session_locked();

  if (result.status == "error") {
    return result;
  }

  impl_->inactive_reason = "stopped";
  impl_->inactive_detail = "live view stopped";
  result.ok = true;
  result.status = "live_view_stopped";
  result.detail = "live view stopped";
  return result;
}

LiveViewStatus EdsdkLiveViewSession::status() const {
  LiveViewStatus result;
  std::lock_guard<std::mutex> lock(impl_->mutex);

  result.ok = true;
  result.active = impl_->live_view_enabled && impl_->camera != nullptr;
  result.status = result.active ? "live_view_active" : "live_view_inactive";
  result.detail = result.active ? "live view session is active" : impl_->inactive_detail;
  result.inactive_reason = result.active ? "" : impl_->inactive_reason;
  result.recovery_action = result.active ? "" : LiveViewRecoveryActionForInactiveReason(impl_->inactive_reason);
  result.camera = impl_->camera_info;
  result.camera_index = impl_->camera_index;
  result.camera_discovery_seconds = impl_->camera_discovery_seconds;
  return result;
}

void EdsdkLiveViewSession::destroy_session_locked() {
  if (impl_->camera != nullptr && impl_->has_original_output_device) {
    EdsSetPropertyData(impl_->camera,
                       kEdsPropID_Evf_OutputDevice,
                       0,
                       sizeof(impl_->original_output_device),
                       &impl_->original_output_device);
  }

  if (impl_->session_open && impl_->camera != nullptr) {
    EdsCloseSession(impl_->camera);
  }

  ReleaseRef(impl_->camera);

  if (impl_->sdk_initialized) {
    ReleaseSdkReference();
  }

  impl_->sdk_initialized = false;
  impl_->session_open = false;
  impl_->live_view_enabled = false;
  impl_->handlers_registered = false;
  impl_->has_original_output_device = false;
  impl_->original_output_device = 0;
  impl_->camera_info = {};
  impl_->camera_index = 0;
  impl_->camera_discovery_seconds = 5;

  ResetEventState(impl_->event_state);
}
