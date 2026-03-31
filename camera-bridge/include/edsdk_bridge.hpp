#pragma once

#include <cstdint>
#include <functional>
#include <memory>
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

struct SdkSessionResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct FocusRequest {
  int camera_index = 0;
  int camera_discovery_seconds = 5;
  int autofocus_timeout_seconds = 5;
  std::function<void(const BridgeDiagnostic&)> diagnostic_callback;
};

struct FocusResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::string recovery_action;
  CameraInfo camera;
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
  std::string recovery_action;
  CameraInfo camera;
  std::string saved_path;
  std::vector<std::string> saved_paths;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct LiveViewStartRequest {
  int camera_index = 0;
  int camera_discovery_seconds = 5;
  std::function<void(const BridgeDiagnostic&)> diagnostic_callback;
};

struct LiveViewStartResult {
  bool ok = false;
  std::string status;
  std::string detail;
  CameraInfo camera;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct LiveViewFrameResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::string recovery_action;
  CameraInfo camera;
  std::vector<std::uint8_t> jpeg_bytes;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct LiveViewStopResult {
  bool ok = false;
  std::string status;
  std::string detail;
  std::vector<BridgeDiagnostic> diagnostics;
};

struct LiveViewStatus {
  bool ok = false;
  bool active = false;
  std::string status;
  std::string detail;
  std::string inactive_reason;
  std::string recovery_action;
  CameraInfo camera;
  int camera_index = 0;
  int camera_discovery_seconds = 5;
};

class EdsdkBridge {
 public:
  DetectionResult probe(bool watch_for_camera = false, int watch_seconds = 0) const;
  FocusResult focus_camera(const FocusRequest& request) const;
  CaptureResult capture_photo(const CaptureRequest& request) const;
};

class EdsdkSdkKeepAlive {
 public:
  EdsdkSdkKeepAlive();
  ~EdsdkSdkKeepAlive();

  EdsdkSdkKeepAlive(const EdsdkSdkKeepAlive&) = delete;
  EdsdkSdkKeepAlive& operator=(const EdsdkSdkKeepAlive&) = delete;

  SdkSessionResult start();

 private:
  bool active_ = false;
};

class EdsdkLiveViewSession {
 public:
  EdsdkLiveViewSession();
  ~EdsdkLiveViewSession();

  EdsdkLiveViewSession(const EdsdkLiveViewSession&) = delete;
  EdsdkLiveViewSession& operator=(const EdsdkLiveViewSession&) = delete;

  LiveViewStartResult start(const LiveViewStartRequest& request);
  LiveViewFrameResult download_frame();
  FocusResult focus_camera(const FocusRequest& request);
  CaptureResult capture_photo(const CaptureRequest& request);
  LiveViewStopResult stop();
  LiveViewStatus status() const;

 private:
  void destroy_session_locked();

  struct Impl;
  std::unique_ptr<Impl> impl_;
};
