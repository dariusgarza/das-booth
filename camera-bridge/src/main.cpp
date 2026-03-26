#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string>

#include "edsdk_bridge.hpp"

int main(int argc, char* argv[]) {
  std::cout << "camera-bridge: initializing Canon EDSDK\n";

  bool watch_for_camera = false;
  int watch_seconds = 0;
  if (argc == 3 && std::string(argv[1]) == "--watch") {
    watch_for_camera = true;
    watch_seconds = std::atoi(argv[2]);
    if (watch_seconds < 1) {
      std::cerr << "watch seconds must be >= 1\n";
      return 2;
    }
    std::cout << "camera-bridge: watching for camera for " << watch_seconds << " second(s)\n";
  }

  const EdsdkBridge bridge;
  const DetectionResult result = bridge.probe(watch_for_camera, watch_seconds);

  if (!result.ok) {
    std::cerr << "camera status: error\n";
    std::cerr << result.detail << '\n';
    return 1;
  }

  std::cout << "camera status: " << result.status << '\n';
  std::cout << result.detail << '\n';

  for (const ProbeDiagnostic& diagnostic : result.diagnostics) {
    std::cout << "[diag] " << diagnostic.step << ": " << diagnostic.detail;
    if (diagnostic.error_code != 0) {
      std::cout << " (0x" << std::hex << std::uppercase << diagnostic.error_code << std::dec << ')';
    }
    std::cout << '\n';
  }

  for (std::size_t index = 0; index < result.cameras.size(); ++index) {
    const CameraInfo& camera = result.cameras[index];
    std::cout << '[' << index << "] "
              << camera.device_description
              << " (" << camera.port_name
              << ", subtype=" << camera.device_sub_type << ")\n";
  }

  return 0;
}
