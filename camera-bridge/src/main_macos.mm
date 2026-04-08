#import <AppKit/AppKit.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <ostream>
#include <string>

#include "camera_api_server.hpp"
#include "edsdk_bridge.hpp"

namespace {

void PrintLiveDiagnostic(std::ostream& stream, const BridgeDiagnostic& diagnostic) {
  stream << "[live] " << diagnostic.step << ": " << diagnostic.detail;
  if (diagnostic.error_code != 0) {
    stream << " (0x" << std::hex << std::uppercase << diagnostic.error_code << std::dec << ')';
  }
  stream << '\n' << std::flush;
}

void PrintDiagnostics(std::ostream& stream, const std::vector<BridgeDiagnostic>& diagnostics) {
  for (const BridgeDiagnostic& diagnostic : diagnostics) {
    stream << "[diag] " << diagnostic.step << ": " << diagnostic.detail;
    if (diagnostic.error_code != 0) {
      stream << " (0x" << std::hex << std::uppercase << diagnostic.error_code << std::dec << ')';
    }
    stream << '\n';
  }
}

void PrintUsage(std::ostream& stream) {
  stream << "usage:\n";
  stream << "  camera-bridge-app\n";
  stream << "  camera-bridge-app --watch <seconds>\n";
  stream << "  camera-bridge-app probe [--watch <seconds>]\n";
  stream << "  camera-bridge-app focus [--camera-index <index>] [--discovery-seconds <seconds>]\n";
  stream << "                         [--autofocus-timeout <seconds>]\n";
  stream << "  camera-bridge-app snapshot --output-file <path> [--camera-index <index>]\n";
  stream << "                             [--discovery-seconds <seconds>]\n";
  stream << "  camera-bridge-app capture --output-dir <path> [--camera-index <index>] [--skip-autofocus]\n";
  stream << "                            [--strict-autofocus] [--discovery-seconds <seconds>]\n";
  stream << "                            [--autofocus-timeout <seconds>]\n";
  stream << "                            [--capture-timeout <seconds>]\n";
  stream << "  camera-bridge-app serve [--host <ipv4>] [--port <port>] [--output-dir <path>]\n";
  stream << "                          [--discovery-seconds <seconds>] [--input-mappings <path>]\n";
  stream << "                          [--hid-input]\n";
}

struct SnapshotRequest {
  std::string output_file;
  int camera_index = 0;
  int camera_discovery_seconds = 10;
};

struct FocusCliRequest {
  int camera_index = 0;
  int camera_discovery_seconds = 10;
  int autofocus_timeout_seconds = 5;
};

bool ParsePositiveInt(const char* value, const char* flag, int& out_value) {
  const long parsed = std::strtol(value, nullptr, 10);
  if (parsed < 1 || parsed > 86400) {
    std::cerr << flag << " must be between 1 and 86400\n";
    return false;
  }

  out_value = static_cast<int>(parsed);
  return true;
}

bool ParseNonNegativeInt(const char* value, const char* flag, int& out_value) {
  const long parsed = std::strtol(value, nullptr, 10);
  if (parsed < 0 || parsed > 1024) {
    std::cerr << flag << " must be between 0 and 1024\n";
    return false;
  }

  out_value = static_cast<int>(parsed);
  return true;
}

bool ParsePort(const char* value, int& out_value) {
  const long parsed = std::strtol(value, nullptr, 10);
  if (parsed < 1 || parsed > 65535) {
    std::cerr << "--port must be between 1 and 65535\n";
    return false;
  }

  out_value = static_cast<int>(parsed);
  return true;
}

bool ParseProbeArgs(int argc, char* argv[], int start_index, bool& watch_for_camera, int& watch_seconds) {
  for (int index = start_index; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--watch") {
      if (index + 1 >= argc || !ParsePositiveInt(argv[index + 1], "--watch", watch_seconds)) {
        return false;
      }
      watch_for_camera = true;
      ++index;
      continue;
    }

    std::cerr << "unknown probe argument: " << arg << '\n';
    return false;
  }

  return true;
}

bool ParseCaptureArgs(int argc, char* argv[], int start_index, CaptureRequest& request) {
  for (int index = start_index; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--output-dir") {
      if (index + 1 >= argc) {
        std::cerr << "--output-dir requires a path\n";
        return false;
      }
      request.output_directory = argv[++index];
      continue;
    }

    if (arg == "--camera-index") {
      if (index + 1 >= argc || !ParseNonNegativeInt(argv[index + 1], "--camera-index", request.camera_index)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--skip-autofocus") {
      request.autofocus = false;
      continue;
    }

    if (arg == "--strict-autofocus") {
      request.allow_capture_on_autofocus_failure = false;
      continue;
    }

    if (arg == "--discovery-seconds") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--discovery-seconds", request.camera_discovery_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--autofocus-timeout") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--autofocus-timeout", request.autofocus_timeout_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--capture-timeout") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--capture-timeout", request.capture_timeout_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    std::cerr << "unknown capture argument: " << arg << '\n';
    return false;
  }

  if (request.output_directory.empty()) {
    std::cerr << "capture requires --output-dir <path>\n";
    return false;
  }

  return true;
}

bool ParseSnapshotArgs(int argc, char* argv[], int start_index, SnapshotRequest& request) {
  for (int index = start_index; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--output-file") {
      if (index + 1 >= argc) {
        std::cerr << "--output-file requires a path\n";
        return false;
      }
      request.output_file = argv[++index];
      continue;
    }

    if (arg == "--camera-index") {
      if (index + 1 >= argc || !ParseNonNegativeInt(argv[index + 1], "--camera-index", request.camera_index)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--discovery-seconds") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--discovery-seconds", request.camera_discovery_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    std::cerr << "unknown snapshot argument: " << arg << '\n';
    return false;
  }

  if (request.output_file.empty()) {
    std::cerr << "snapshot requires --output-file <path>\n";
    return false;
  }

  return true;
}

bool ParseFocusArgs(int argc, char* argv[], int start_index, FocusCliRequest& request) {
  for (int index = start_index; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--camera-index") {
      if (index + 1 >= argc || !ParseNonNegativeInt(argv[index + 1], "--camera-index", request.camera_index)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--discovery-seconds") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--discovery-seconds", request.camera_discovery_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--autofocus-timeout") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--autofocus-timeout", request.autofocus_timeout_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    std::cerr << "unknown focus argument: " << arg << '\n';
    return false;
  }

  return true;
}

bool ParseServeArgs(int argc, char* argv[], int start_index, ApiServerOptions& options) {
  for (int index = start_index; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--host") {
      if (index + 1 >= argc) {
        std::cerr << "--host requires an IPv4 address\n";
        return false;
      }
      options.host = argv[++index];
      continue;
    }

    if (arg == "--port") {
      if (index + 1 >= argc || !ParsePort(argv[index + 1], options.port)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--output-dir") {
      if (index + 1 >= argc) {
        std::cerr << "--output-dir requires a path\n";
        return false;
      }
      options.default_output_directory = argv[++index];
      continue;
    }

    if (arg == "--discovery-seconds") {
      if (index + 1 >= argc ||
          !ParsePositiveInt(argv[index + 1], "--discovery-seconds", options.camera_discovery_seconds)) {
        return false;
      }
      ++index;
      continue;
    }

    if (arg == "--input-mappings") {
      if (index + 1 >= argc) {
        std::cerr << "--input-mappings requires a path\n";
        return false;
      }
      options.input_mappings_path = argv[++index];
      continue;
    }

    if (arg == "--hid-input") {
      options.native_input_source = NativeInputSource::Hid;
      continue;
    }

    std::cerr << "unknown serve argument: " << arg << '\n';
    return false;
  }

  return true;
}

void PrintResult(std::ostream& stream, const DetectionResult& result) {
  if (!result.ok) {
    stream << "camera status: error\n";
    stream << result.detail << '\n';
    PrintDiagnostics(stream, result.diagnostics);
    return;
  }

  stream << "camera status: " << result.status << '\n';
  stream << result.detail << '\n';
  PrintDiagnostics(stream, result.diagnostics);

  for (std::size_t index = 0; index < result.cameras.size(); ++index) {
    const CameraInfo& camera = result.cameras[index];
    stream << '[' << index << "] "
           << camera.device_description
           << " (" << camera.port_name
           << ", subtype=" << camera.device_sub_type << ")\n";
  }
}

void PrintResult(std::ostream& stream, const CaptureResult& result) {
  if (!result.ok) {
    stream << "camera status: " << (result.status.empty() ? "error" : result.status) << '\n';
    stream << result.detail << '\n';
    PrintDiagnostics(stream, result.diagnostics);
    return;
  }

  stream << "camera status: " << result.status << '\n';
  stream << result.detail << '\n';
  PrintDiagnostics(stream, result.diagnostics);

  stream << "camera: "
         << result.camera.device_description
         << " (" << result.camera.port_name
         << ", subtype=" << result.camera.device_sub_type << ")\n";
  stream << "saved path: " << result.saved_path << '\n';
}

void PrintResult(std::ostream& stream, const FocusResult& result) {
  if (!result.ok) {
    stream << "camera status: " << (result.status.empty() ? "error" : result.status) << '\n';
    stream << result.detail << '\n';
    PrintDiagnostics(stream, result.diagnostics);
    return;
  }

  stream << "camera status: " << result.status << '\n';
  stream << result.detail << '\n';
  PrintDiagnostics(stream, result.diagnostics);
  stream << "camera: "
         << result.camera.device_description
         << " (" << result.camera.port_name
         << ", subtype=" << result.camera.device_sub_type << ")\n";
}

}  // namespace

int main(int argc, char* argv[]) {
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

    std::ofstream log_file("/tmp/camera-bridge-app.log", std::ios::trunc);
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    if (log_file.is_open()) {
      log_file << std::unitbuf;
    }

    if (argc >= 2) {
      const std::string first_arg = argv[1];
      if (first_arg == "--help" || first_arg == "-h") {
        PrintUsage(std::cout);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 0;
      }
    }

    const EdsdkBridge bridge;

    if (argc == 1 || (argc >= 2 && std::string(argv[1]) == "--watch") ||
        (argc >= 2 && std::string(argv[1]) == "probe")) {
      std::cout << "camera-bridge-app: initializing Canon EDSDK\n";
      if (log_file.is_open()) {
        log_file << "camera-bridge-app: initializing Canon EDSDK\n";
      }

      bool watch_for_camera = false;
      int watch_seconds = 0;
      const int start_index = argc >= 2 && std::string(argv[1]) == "probe" ? 2 : 1;
      if (!ParseProbeArgs(argc, argv, start_index, watch_for_camera, watch_seconds)) {
        PrintUsage(std::cerr);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 2;
      }

      if (watch_for_camera) {
        std::cout << "camera-bridge-app: watching for camera for " << watch_seconds << " second(s)\n";
        if (log_file.is_open()) {
          log_file << "camera-bridge-app: watching for camera for " << watch_seconds << " second(s)\n";
        }
      }

      const DetectionResult result = bridge.probe(watch_for_camera, watch_seconds);
      PrintResult(std::cout, result);
      if (log_file.is_open()) {
        PrintResult(log_file, result);
      }
      return result.ok ? 0 : 1;
    }

    if (std::string(argv[1]) == "capture") {
      CaptureRequest request;
      if (!ParseCaptureArgs(argc, argv, 2, request)) {
        PrintUsage(std::cerr);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 2;
      }

      std::cout << "camera-bridge-app: initializing Canon EDSDK\n";
      std::cout << "camera-bridge-app: capturing to " << request.output_directory << '\n';
      if (log_file.is_open()) {
        log_file << "camera-bridge-app: initializing Canon EDSDK\n";
        log_file << "camera-bridge-app: capturing to " << request.output_directory << '\n';
      }
      request.diagnostic_callback = [&log_file](const BridgeDiagnostic& diagnostic) {
        PrintLiveDiagnostic(std::cerr, diagnostic);
        if (log_file.is_open()) {
          PrintLiveDiagnostic(log_file, diagnostic);
        }
      };

      const CaptureResult result = bridge.capture_photo(request);
      PrintResult(std::cout, result);
      if (log_file.is_open()) {
        PrintResult(log_file, result);
      }
      return result.ok ? 0 : 1;
    }

    if (std::string(argv[1]) == "focus") {
      FocusCliRequest request;
      if (!ParseFocusArgs(argc, argv, 2, request)) {
        PrintUsage(std::cerr);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 2;
      }

      std::cout << "camera-bridge-app: initializing Canon EDSDK\n";
      if (log_file.is_open()) {
        log_file << "camera-bridge-app: initializing Canon EDSDK\n";
      }

      FocusRequest focus_request;
      focus_request.camera_index = request.camera_index;
      focus_request.camera_discovery_seconds = request.camera_discovery_seconds;
      focus_request.autofocus_timeout_seconds = request.autofocus_timeout_seconds;
      focus_request.diagnostic_callback = [&log_file](const BridgeDiagnostic& diagnostic) {
        PrintLiveDiagnostic(std::cerr, diagnostic);
        if (log_file.is_open()) {
          PrintLiveDiagnostic(log_file, diagnostic);
        }
      };

      const FocusResult result = bridge.focus_camera(focus_request);
      PrintResult(std::cout, result);
      if (log_file.is_open()) {
        PrintResult(log_file, result);
      }
      return result.ok ? 0 : 1;
    }

    if (std::string(argv[1]) == "snapshot") {
      SnapshotRequest request;
      if (!ParseSnapshotArgs(argc, argv, 2, request)) {
        PrintUsage(std::cerr);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 2;
      }

      std::cout << "camera-bridge-app: initializing Canon EDSDK for live-view snapshot\n";
      std::cout << "camera-bridge-app: writing snapshot to " << request.output_file << '\n';
      if (log_file.is_open()) {
        log_file << "camera-bridge-app: initializing Canon EDSDK for live-view snapshot\n";
        log_file << "camera-bridge-app: writing snapshot to " << request.output_file << '\n';
      }

      LiveViewStartRequest live_view_request;
      live_view_request.camera_index = request.camera_index;
      live_view_request.camera_discovery_seconds = request.camera_discovery_seconds;
      live_view_request.diagnostic_callback = [&log_file](const BridgeDiagnostic& diagnostic) {
        PrintLiveDiagnostic(std::cerr, diagnostic);
        if (log_file.is_open()) {
          PrintLiveDiagnostic(log_file, diagnostic);
        }
      };

      EdsdkLiveViewSession session;
      const LiveViewStartResult start_result = session.start(live_view_request);
      if (!start_result.ok) {
        std::cerr << start_result.detail << '\n';
        PrintDiagnostics(std::cerr, start_result.diagnostics);
        if (log_file.is_open()) {
          log_file << start_result.detail << '\n';
          PrintDiagnostics(log_file, start_result.diagnostics);
        }
        session.stop();
        return 1;
      }

      const LiveViewFrameResult frame_result = session.download_frame();
      if (!frame_result.ok) {
        std::cerr << frame_result.detail << '\n';
        PrintDiagnostics(std::cerr, frame_result.diagnostics);
        if (log_file.is_open()) {
          log_file << frame_result.detail << '\n';
          PrintDiagnostics(log_file, frame_result.diagnostics);
        }
        session.stop();
        return 1;
      }

      std::error_code fs_error;
      const std::filesystem::path output_path = std::filesystem::absolute(request.output_file, fs_error);
      if (fs_error) {
        std::cerr << "failed to resolve output file path: " << fs_error.message() << '\n';
        session.stop();
        return 1;
      }

      std::filesystem::create_directories(output_path.parent_path(), fs_error);
      if (fs_error) {
        std::cerr << "failed to create snapshot directory: " << fs_error.message() << '\n';
        session.stop();
        return 1;
      }

      std::ofstream output_file(output_path, std::ios::binary | std::ios::trunc);
      if (!output_file.is_open()) {
        std::cerr << "failed to open snapshot output file\n";
        session.stop();
        return 1;
      }
      output_file.write(reinterpret_cast<const char*>(frame_result.jpeg_bytes.data()),
                        static_cast<std::streamsize>(frame_result.jpeg_bytes.size()));
      output_file.close();

      const LiveViewStopResult stop_result = session.stop();
      if (!stop_result.ok) {
        PrintDiagnostics(std::cerr, stop_result.diagnostics);
        if (log_file.is_open()) {
          PrintDiagnostics(log_file, stop_result.diagnostics);
        }
      }

      std::cout << "saved path: " << output_path.string() << '\n';
      if (log_file.is_open()) {
        log_file << "saved path: " << output_path.string() << '\n';
      }
      return 0;
    }

    if (std::string(argv[1]) == "serve") {
      ApiServerOptions options;
      if (!ParseServeArgs(argc, argv, 2, options)) {
        PrintUsage(std::cerr);
        if (log_file.is_open()) {
          PrintUsage(log_file);
        }
        return 2;
      }

      std::cout << "camera-bridge-app: starting local API server\n";
      if (log_file.is_open()) {
        log_file << "camera-bridge-app: starting local API server\n";
      }

      CameraApiServer server(bridge);
      return server.serve(options);
    }

    std::cerr << "unknown command: " << argv[1] << '\n';
    PrintUsage(std::cerr);
    if (log_file.is_open()) {
      log_file << "unknown command: " << argv[1] << '\n';
      PrintUsage(log_file);
    }
    return 2;
  }
}
