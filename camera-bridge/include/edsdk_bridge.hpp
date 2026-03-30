#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct CameraInfo {
  std::string device_description;
  std::string port_name;
  unsigned int device_sub_type = 0;
};

struct BridgeDiagnostic {
  std::string step;
  std::string detail;
  std::uint32_t error_code = 0;
};

struct DetectionResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::vector<CameraInfo> cameras;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct CaptureRequest {
  std::string output_directory;
  int camera_index = 0;
  bool autofocus = true;
  bool allow_capture_on_autofocus_failure = true;
  int camera_discovery_seconds = 5;
  int autofocus_timeout_seconds = 5;
  int capture_timeout_seconds = 15;
  std::function<void(const BridgeDiagnostic&)> diagnostic_callback;
};

struct CaptureResult {
  bool ok = false;
  std::string status;
  std::string detail;
  CameraInfo camera;
  std::string saved_path;
  std::vector<BridgeDiagnostic> diagnostics;
};

class EdsdkBridge {
 public:
  DetectionResult probe(bool watch_for_camera = false, int watch_seconds = 0) const;
  CaptureResult capture_photo(const CaptureRequest& request) const;
};
