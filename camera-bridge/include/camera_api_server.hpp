#pragma once

#include <string>

class EdsdkBridge;

struct ApiServerOptions {
  std::string host = "127.0.0.1";
  int port = 8787;
  std::string default_output_directory = "/tmp/das-booth-captures";
  std::string input_mappings_path = "config/input-mappings.json";
  int camera_discovery_seconds = 10;
  bool enable_stdin_input = false;
};

class CameraApiServer {
 public:
  explicit CameraApiServer(const EdsdkBridge& bridge);

  int serve(const ApiServerOptions& options) const;

 private:
  const EdsdkBridge& bridge_;
};
