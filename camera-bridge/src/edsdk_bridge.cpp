#include "edsdk_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "EDSDK.h"
#include "EDSDKErrors.h"

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_camera_added {false};
thread_local const std::function<void(const BridgeDiagnostic&)>* g_diagnostic_callback = nullptr;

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

class SdkLifetime {
 public:
  ~SdkLifetime() {
    if (initialized_) {
      EdsTerminateSDK();
    }
  }

  void MarkInitialized() { initialized_ = true; }

 private:
  bool initialized_ = false;
};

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
      ReleaseRef(transfer);
    }
  }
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
  const EdsError error = EdsInitializeSDK();
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsInitializeSDK", "failed to initialize Canon EDSDK", error);
    result.status = "error";
    result.detail = "failed to initialize Canon EDSDK: " + FormatError(error);
    return false;
  }

  sdk_lifetime.MarkInitialized();
  AddDiagnostic(result, "EdsInitializeSDK", "initialized Canon EDSDK");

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
    result.status = "error";
    result.detail = "failed to access camera at index " + std::to_string(camera_index) + ": " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to read device info for camera index " + std::to_string(camera_index) +
                    ": " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to register object event handler: " + FormatError(error);
    return false;
  }
  AddDiagnostic(result, "EdsSetObjectEventHandler", "registered object event handler");

  error = EdsSetCameraStateEventHandler(camera, kEdsStateEvent_All, HandleStateEvent, &state);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCameraStateEventHandler", "failed to register state event handler", error);
    result.status = "error";
    result.detail = "failed to register state event handler: " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to open camera session: " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to set save destination to host: " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to report host capacity to camera: " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to trigger autofocus: " + FormatError(error);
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
    result.status = "error";
    result.detail = "failed to release shutter button after autofocus: " + FormatError(error);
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

template <typename ResultT>
bool DownloadDirectoryItem(ResultT& result,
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
  result.saved_path = destination.string();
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

CaptureResult EdsdkBridge::capture_photo(const CaptureRequest& request) const {
  CaptureResult result;
  const ScopedDiagnosticCallback diagnostic_callback(request.diagnostic_callback);

  if (request.output_directory.empty()) {
    result.status = "error";
    result.detail = "output directory is required for capture";
    AddDiagnostic(result, "CaptureRequest", "missing output directory");
    return result;
  }

  std::filesystem::path output_directory = request.output_directory;
  std::error_code fs_error;
  std::filesystem::create_directories(output_directory, fs_error);
  if (fs_error) {
    result.status = "error";
    result.detail = "failed to create output directory " + output_directory.string() + ": " + fs_error.message();
    AddDiagnostic(result, "Filesystem", "failed to create output directory");
    return result;
  }

  output_directory = std::filesystem::absolute(output_directory, fs_error);
  if (fs_error) {
    result.status = "error";
    result.detail = "failed to resolve output directory " + request.output_directory + ": " + fs_error.message();
    AddDiagnostic(result, "Filesystem", "failed to resolve output directory");
    return result;
  }

  AddDiagnostic(result, "Filesystem", "capture output directory is " + output_directory.string());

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
    result.status = "error";
    result.detail = "failed to trigger still capture: " + FormatError(capture_error);
    return result;
  }
  AddDiagnostic(result,
                "EdsSendCommand",
                "triggered still capture in " +
                    FormatElapsed(Clock::now() - take_picture_started_at));

  EdsDirectoryItemRef directory_item = nullptr;
  if (!WaitForTransferRequest(
          result, event_state, selection.camera, request.capture_timeout_seconds, directory_item)) {
    return result;
  }
  RefLifetime<EdsDirectoryItemRef> directory_item_lifetime(directory_item);

  const bool downloaded = DownloadDirectoryItem(result, directory_item, output_directory);
  if (!downloaded) {
    return result;
  }

  result.ok = true;
  result.status = "captured";
  result.detail = "captured photo to " + result.saved_path;
  return result;
}
