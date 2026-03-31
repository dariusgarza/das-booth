#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "edsdk_bridge.hpp"

enum class NormalizedActionType {
  Unknown,
  Capture,
  Focus,
  CountdownStart,
};

struct NormalizedAction {
  NormalizedActionType type = NormalizedActionType::Unknown;
  int camera_index = 0;
  std::string output_directory;
  bool autofocus = true;
  bool allow_capture_on_autofocus_failure = true;
  int discovery_seconds = 10;
  int autofocus_timeout_seconds = 5;
  int capture_timeout_seconds = 15;
};

struct InputMapping {
  std::string id;
  std::string input;
  std::string source;
  bool enabled = true;
  NormalizedAction action;
};

struct InputMappingsConfig {
  int version = 2;
  std::vector<InputMapping> mappings;
};

struct ActionExecutionResult {
  NormalizedAction action;
  bool ok = false;
  std::string status;
  std::string detail;
  FocusResult focus_result;
  CaptureResult capture_result;
};

std::string EscapeJsonString(std::string_view input);
std::string NormalizedActionTypeName(NormalizedActionType type);
std::string DescribeNormalizedAction(const NormalizedAction& action);

bool LoadInputMappings(const std::filesystem::path& path,
                       std::string_view default_output_directory,
                       int default_discovery_seconds,
                       InputMappingsConfig& config,
                       std::string& error_detail);

std::string InputMappingsConfigJson(const InputMappingsConfig& config);

std::vector<InputMapping> FindInputMappings(const InputMappingsConfig& config, std::string_view input);

NormalizedAction CaptureActionFromRequest(const CaptureRequest& request);
NormalizedAction FocusActionFromRequest(const FocusRequest& request);

ActionExecutionResult ExecuteNormalizedAction(
    const NormalizedAction& action,
    const EdsdkBridge& bridge,
    EdsdkLiveViewSession& live_view_session,
    const std::function<void(const BridgeDiagnostic&)>& diagnostic_callback);
