#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct CameraInfo {
  std::string device_description;
  std::string port_name;
  unsigned int device_sub_type = 0;
};

struct ProbeDiagnostic {
  std::string step;
  std::string detail;
  std::uint32_t error_code = 0;
};

struct DetectionResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::vector<CameraInfo> cameras;
  std::vector<ProbeDiagnostic> diagnostics;
};

class EdsdkBridge {
 public:
  DetectionResult probe(bool watch_for_camera = false, int watch_seconds = 0) const;
};
