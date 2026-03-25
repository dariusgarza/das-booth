#include "edsdk_bridge.hpp"

#include <iomanip>
#include <sstream>

#include "EDSDK.h"
#include "EDSDKErrors.h"

namespace {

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

}  // namespace

DetectionResult EdsdkBridge::probe() const {
  DetectionResult result;
  EdsCameraListRef camera_list = nullptr;
  SdkLifetime sdk_lifetime;

  EdsError error = EdsInitializeSDK();
  if (error != EDS_ERR_OK) {
    result.status = "error";
    result.detail = "failed to initialize Canon EDSDK: " + FormatError(error);
    return result;
  }
  sdk_lifetime.MarkInitialized();

  error = EdsGetCameraList(&camera_list);
  if (error != EDS_ERR_OK) {
    result.status = "error";
    result.detail = "failed to query camera list: " + FormatError(error);
    return result;
  }

  EdsUInt32 count = 0;
  error = EdsGetChildCount(camera_list, &count);
  if (error != EDS_ERR_OK) {
    ReleaseRef(camera_list);
    result.status = "error";
    result.detail = "failed to count connected cameras: " + FormatError(error);
    return result;
  }

  result.ok = true;

  if (count == 0) {
    ReleaseRef(camera_list);
    result.status = "disconnected";
    result.detail = "no cameras detected";
    return result;
  }

  for (EdsUInt32 index = 0; index < count; ++index) {
    EdsCameraRef camera = nullptr;
    error = EdsGetChildAtIndex(camera_list, static_cast<EdsInt32>(index), &camera);
    if (error != EDS_ERR_OK) {
      continue;
    }

    EdsDeviceInfo device_info {};
    error = EdsGetDeviceInfo(camera, &device_info);
    if (error == EDS_ERR_OK) {
      CameraInfo info;
      info.device_description = device_info.szDeviceDescription;
      info.port_name = device_info.szPortName;
      info.device_sub_type = device_info.deviceSubType;
      result.cameras.push_back(info);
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
