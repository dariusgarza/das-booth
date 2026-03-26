#include "edsdk_bridge.hpp"

#include <atomic>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>

#include "EDSDK.h"
#include "EDSDKErrors.h"

namespace {

std::atomic<bool> g_camera_added {false};

template <typename T>
void ReleaseRef(T& ref) {
  if (ref != nullptr) {
    EdsRelease(ref);
    ref = nullptr;
  }
}

std::string FormatError(EdsError error) {
  std::ostringstream stream;
  stream << "EDSDK error 0x" << std::hex << std::uppercase << error;
  return stream.str();
}

void AddDiagnostic(DetectionResult& result,
                   std::string step,
                   std::string detail,
                   EdsError error = EDS_ERR_OK) {
  ProbeDiagnostic diagnostic;
  diagnostic.step = std::move(step);
  diagnostic.detail = std::move(detail);
  diagnostic.error_code = error;
  result.diagnostics.push_back(std::move(diagnostic));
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

EdsError EDSCALLBACK HandleCameraAdded(EdsVoid*) {
  g_camera_added.store(true);
  return EDS_ERR_OK;
}

#ifdef __APPLE__
void ProcessMacRunLoop(double seconds) {
  CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
}
#endif

}  // namespace

DetectionResult EdsdkBridge::probe(bool watch_for_camera, int watch_seconds) const {
  DetectionResult result;
  SdkLifetime sdk_lifetime;

  EdsError error = EdsInitializeSDK();
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsInitializeSDK", "failed to initialize Canon EDSDK", error);
    result.status = "error";
    result.detail = "failed to initialize Canon EDSDK: " + FormatError(error);
    return result;
  }
  sdk_lifetime.MarkInitialized();
  AddDiagnostic(result, "EdsInitializeSDK", "initialized Canon EDSDK");

  g_camera_added.store(false);
  error = EdsSetCameraAddedHandler(HandleCameraAdded, nullptr);
  if (error != EDS_ERR_OK) {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "failed to register camera-added callback", error);
  } else {
    AddDiagnostic(result, "EdsSetCameraAddedHandler", "registered camera-added callback");
  }

#ifdef __APPLE__
  ProcessMacRunLoop(1.0);
  AddDiagnostic(result, "CFRunLoopRunInMode", "processed macOS run loop for 1.0 second after SDK init");
#endif

  const int max_attempts = watch_for_camera && watch_seconds > 0 ? watch_seconds : 5;
  EdsCameraListRef camera_list = nullptr;
  EdsUInt32 count = 0;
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
      return result;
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
      return result;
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

#ifdef __APPLE__
    if (attempt < max_attempts) {
      ProcessMacRunLoop(1.0);
      AddDiagnostic(result,
                    "CFRunLoopRunInMode",
                    "processed macOS run loop for 1.0 second before retry " + std::to_string(attempt + 1));
    }
#endif
  }

  result.ok = true;

  if (count == 0) {
    ReleaseRef(camera_list);
    result.status = "disconnected";
    result.detail = "no cameras detected after " + std::to_string(max_attempts) + " enumeration attempts";
    return result;
  }

  for (EdsUInt32 index = 0; index < count; ++index) {
    EdsCameraRef camera = nullptr;
    error = EdsGetChildAtIndex(camera_list, static_cast<EdsInt32>(index), &camera);
    if (error != EDS_ERR_OK) {
      AddDiagnostic(result,
                    "EdsGetChildAtIndex",
                    "failed to access camera at index " + std::to_string(index),
                    error);
      continue;
    }
    AddDiagnostic(result, "EdsGetChildAtIndex", "opened camera ref at index " + std::to_string(index));

    EdsDeviceInfo device_info {};
    error = EdsGetDeviceInfo(camera, &device_info);
    if (error == EDS_ERR_OK) {
      CameraInfo info;
      info.device_description = device_info.szDeviceDescription;
      info.port_name = device_info.szPortName;
      info.device_sub_type = device_info.deviceSubType;
      result.cameras.push_back(info);
      AddDiagnostic(result,
                    "EdsGetDeviceInfo",
                    "camera[" + std::to_string(index) + "] " + info.device_description + " via " + info.port_name);
    } else {
      AddDiagnostic(result,
                    "EdsGetDeviceInfo",
                    "failed to read device info for camera index " + std::to_string(index),
                    error);
    }

    ReleaseRef(camera);
  }

  ReleaseRef(camera_list);

  if (result.cameras.empty()) {
    result.status = "connected";
    result.detail = "camera objects detected, but device metadata could not be read";
    return result;
  }

  result.status = "connected";
  result.detail = "detected " + std::to_string(result.cameras.size()) + " camera(s)";
  return result;
}
