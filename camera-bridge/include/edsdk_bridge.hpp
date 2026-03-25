#pragma once

#include <string>
#include <vector>

struct CameraInfo {
  std::string device_description;
  std::string port_name;
  unsigned int device_sub_type = 0;
};

struct DetectionResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::vector<CameraInfo> cameras;
};

class EdsdkBridge {
 public:
  DetectionResult probe() const;
};
