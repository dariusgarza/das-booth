#include <cstddef>
#include <iostream>

#include "edsdk_bridge.hpp"

int main() {
  std::cout << "camera-bridge: initializing Canon EDSDK\n";

  const EdsdkBridge bridge;
  const DetectionResult result = bridge.probe();

  if (!result.ok) {
    std::cerr << "camera status: error\n";
    std::cerr << result.detail << '\n';
    return 1;
  }

  std::cout << "camera status: " << result.status << '\n';
  std::cout << result.detail << '\n';

  for (std::size_t index = 0; index < result.cameras.size(); ++index) {
    const CameraInfo& camera = result.cameras[index];
    std::cout << '[' << index << "] "
              << camera.device_description
              << " (" << camera.port_name
              << ", subtype=" << camera.device_sub_type << ")\n";
  }

  return 0;
}
