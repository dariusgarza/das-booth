#import <AppKit/AppKit.h>

#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

#include "edsdk_bridge.hpp"

namespace {

void PrintResult(const DetectionResult& result) {
  if (!result.ok) {
    std::cerr << "camera status: error\n";
    std::cerr << result.detail << '\n';
    return;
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
}

void PrintResult(std::ostream& stream, const DetectionResult& result) {
  if (!result.ok) {
    stream << "camera status: error\n";
    stream << result.detail << '\n';
    return;
  }

  stream << "camera status: " << result.status << '\n';
  stream << result.detail << '\n';

  for (const ProbeDiagnostic& diagnostic : result.diagnostics) {
    stream << "[diag] " << diagnostic.step << ": " << diagnostic.detail;
    if (diagnostic.error_code != 0) {
      stream << " (0x" << std::hex << std::uppercase << diagnostic.error_code << std::dec << ')';
    }
    stream << '\n';
  }

  for (std::size_t index = 0; index < result.cameras.size(); ++index) {
    const CameraInfo& camera = result.cameras[index];
    stream << '[' << index << "] "
           << camera.device_description
           << " (" << camera.port_name
           << ", subtype=" << camera.device_sub_type << ")\n";
  }
}

}  // namespace

int main(int argc, char* argv[]) {
  @autoreleasepool {
    // Mirror a normal Cocoa app startup instead of a bare executable.
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

    std::cout << "camera-bridge-app: initializing Canon EDSDK\n";

    bool watch_for_camera = false;
    int watch_seconds = 0;
    if (argc == 3 && std::string(argv[1]) == "--watch") {
      watch_for_camera = true;
      watch_seconds = std::atoi(argv[2]);
      if (watch_seconds < 1) {
        std::cerr << "watch seconds must be >= 1\n";
        return 2;
      }
      std::cout << "camera-bridge-app: watching for camera for " << watch_seconds << " second(s)\n";
    }

    const EdsdkBridge bridge;
    const DetectionResult result = bridge.probe(watch_for_camera, watch_seconds);
    PrintResult(result);

    std::ofstream log_file("/tmp/camera-bridge-app.log", std::ios::trunc);
    if (log_file.is_open()) {
      log_file << "camera-bridge-app: initializing Canon EDSDK\n";
      if (watch_for_camera) {
        log_file << "camera-bridge-app: watching for camera for " << watch_seconds << " second(s)\n";
      }
      PrintResult(log_file, result);
    }

    return result.ok ? 0 : 1;
  }

  std::ofstream log_file("/tmp/camera-bridge-app.log", std::ios::trunc);
  if (log_file.is_open()) {
    log_file << "camera-bridge-app: unexpected fallthrough\n";
  }
  return 1;
}
