#include "camera_api_server.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <csignal>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "edsdk_bridge.hpp"
#include "normalized_actions.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

std::atomic<bool> g_should_stop {false};

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

struct HttpRequest {
  std::string method;
  std::string path;
  std::string body;
};

struct HttpResponse {
  int status_code = 200;
  std::string status_text = "OK";
  std::string body;
  std::string content_type = "application/json";
};

struct CaptureState {
  bool has_capture = false;
  CaptureResult last_result;
};

struct BridgeOperationState {
  bool active = false;
  std::string name = "idle";
  std::string detail = "bridge is idle";
  std::uint64_t started_at_unix_ms = 0;
  mutable std::mutex mutex;
};

struct PendingRequest {
  HttpRequest request;
  HttpResponse response;
  bool completed = false;
  std::mutex mutex;
  std::condition_variable condition;
};

enum class InputDispatchStatus {
  Executed,
  ConfigError,
  NotMapped,
};

struct InputDispatchResult {
  InputDispatchStatus status = InputDispatchStatus::ConfigError;
  std::string input_id;
  std::string config_error_detail;
  std::vector<InputMapping> mappings;
  std::vector<ActionExecutionResult> results;
};

struct NativeInputThrottleState {
  std::unordered_map<std::string, std::uint64_t> last_seen_input_at_ms;
};

class SocketLifetime {
 public:
  explicit SocketLifetime(SocketHandle handle) : handle_(handle) {}

  ~SocketLifetime() {
    if (handle_ != kInvalidSocket) {
#ifdef _WIN32
      closesocket(handle_);
#else
      close(handle_);
#endif
    }
  }

 private:
  SocketHandle handle_ = kInvalidSocket;
};

void PrintLiveDiagnostic(const BridgeDiagnostic& diagnostic) {
  std::cerr << "[live] " << diagnostic.step << ": " << diagnostic.detail;
  if (diagnostic.error_code != 0) {
    std::cerr << " (0x" << std::hex << std::uppercase << diagnostic.error_code << std::dec << ')';
  }
  std::cerr << '\n' << std::flush;
}

void HandleSignal(int) {
  g_should_stop.store(true);
}

void PumpHostEvents(double seconds) {
#ifdef __APPLE__
  CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
#else
  (void)seconds;
#endif
}

std::uint64_t CurrentUnixTimeMs() {
  const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
  return static_cast<std::uint64_t>(now.time_since_epoch().count());
}

bool ShouldThrottleNativeInput(NativeInputThrottleState& state,
                               std::string_view input_id,
                               std::uint64_t now_ms,
                               std::uint64_t cooldown_ms) {
  const std::string key(input_id);
  const auto existing = state.last_seen_input_at_ms.find(key);
  const bool should_throttle =
      existing != state.last_seen_input_at_ms.end() && now_ms - existing->second < cooldown_ms;
  state.last_seen_input_at_ms[key] = now_ms;
  if (should_throttle) {
    return true;
  }
  return false;
}

void SetBridgeOperationActive(BridgeOperationState& state, std::string name, std::string detail) {
  std::lock_guard<std::mutex> lock(state.mutex);
  state.active = true;
  state.name = std::move(name);
  state.detail = std::move(detail);
  state.started_at_unix_ms = CurrentUnixTimeMs();
}

void SetBridgeOperationIdle(BridgeOperationState& state) {
  std::lock_guard<std::mutex> lock(state.mutex);
  state.active = false;
  state.name = "idle";
  state.detail = "bridge is idle";
  state.started_at_unix_ms = 0;
}

bool IsBridgeOperationActive(const BridgeOperationState& state) {
  std::lock_guard<std::mutex> lock(state.mutex);
  return state.active;
}

class ScopedBridgeOperation {
 public:
  ScopedBridgeOperation(BridgeOperationState& state, std::string name, std::string detail) : state_(state) {
    SetBridgeOperationActive(state_, std::move(name), std::move(detail));
  }

  ~ScopedBridgeOperation() { SetBridgeOperationIdle(state_); }

 private:
  BridgeOperationState& state_;
};

std::string EscapeJson(std::string_view input) {
  std::string escaped;
  escaped.reserve(input.size() + 16);
  for (const char ch : input) {
    switch (ch) {
      case '\\':
        escaped += "\\\\";
        break;
      case '"':
        escaped += "\\\"";
        break;
      case '\b':
        escaped += "\\b";
        break;
      case '\f':
        escaped += "\\f";
        break;
      case '\n':
        escaped += "\\n";
        break;
      case '\r':
        escaped += "\\r";
        break;
      case '\t':
        escaped += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          std::ostringstream stream;
          stream << "\\u" << std::hex << std::uppercase << static_cast<int>(ch & 0xFF);
          escaped += stream.str();
        } else {
          escaped += ch;
        }
        break;
    }
  }
  return escaped;
}

std::string DiagnosticsJson(const std::vector<BridgeDiagnostic>& diagnostics) {
  std::ostringstream stream;
  stream << '[';
  for (std::size_t index = 0; index < diagnostics.size(); ++index) {
    const auto& diagnostic = diagnostics[index];
    if (index > 0) {
      stream << ',';
    }
    stream << '{'
           << "\"step\":\"" << EscapeJson(diagnostic.step) << "\","
           << "\"detail\":\"" << EscapeJson(diagnostic.detail) << "\","
           << "\"errorCode\":" << diagnostic.error_code
           << '}';
  }
  stream << ']';
  return stream.str();
}

std::string CameraJson(const CameraInfo& camera) {
  std::ostringstream stream;
  stream << '{'
         << "\"deviceDescription\":\"" << EscapeJson(camera.device_description) << "\","
         << "\"portName\":\"" << EscapeJson(camera.port_name) << "\","
         << "\"deviceSubType\":" << camera.device_sub_type
         << '}';
  return stream.str();
}

std::string DetectionJson(const DetectionResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"cameras\":[";

  for (std::size_t index = 0; index < result.cameras.size(); ++index) {
    if (index > 0) {
      stream << ',';
    }
    stream << CameraJson(result.cameras[index]);
  }

  stream << "],"
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string CaptureJson(const CaptureResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"recoveryAction\":\"" << EscapeJson(result.recovery_action) << "\","
         << "\"savedPath\":\"" << EscapeJson(result.saved_path) << "\","
         << "\"savedPaths\":[";
  for (std::size_t index = 0; index < result.saved_paths.size(); ++index) {
    if (index > 0) {
      stream << ',';
    }
    stream << "\"" << EscapeJson(result.saved_paths[index]) << "\"";
  }
  stream << "],"
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string FocusJson(const FocusResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"recoveryAction\":\"" << EscapeJson(result.recovery_action) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string ActionExecutionJson(const ActionExecutionResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"actionType\":\"" << EscapeJson(NormalizedActionTypeName(result.action.type)) << "\","
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\"";

  if (result.action.type == NormalizedActionType::Capture) {
    stream << ",\"capture\":" << CaptureJson(result.capture_result);
  } else if (result.action.type == NormalizedActionType::Focus) {
    stream << ",\"focus\":" << FocusJson(result.focus_result);
  }

  stream << '}';
  return stream.str();
}

std::string AggregateActionStatus(const std::vector<ActionExecutionResult>& results) {
  if (results.empty()) {
    return "unknown";
  }

  const std::string& first_status = results.front().status;
  const bool all_same = std::all_of(results.begin(), results.end(), [&](const ActionExecutionResult& result) {
    return result.status == first_status;
  });
  return all_same ? first_status : "mixed";
}

std::string TriggerInputJson(std::string_view input,
                             const std::vector<InputMapping>& mappings,
                             const std::vector<ActionExecutionResult>& results) {
  std::ostringstream stream;
  const bool ok = std::all_of(results.begin(), results.end(), [](const ActionExecutionResult& result) {
    return result.ok;
  });

  std::string detail;
  if (results.empty()) {
    detail = "no action results were produced";
  } else if (results.size() == 1) {
    detail = results.front().detail;
  } else {
    detail = "executed " + std::to_string(results.size()) + " mapping(s) for " + std::string(input);
  }

  stream << '{'
         << "\"ok\":" << (ok ? "true" : "false") << ','
         << "\"input\":\"" << EscapeJson(input) << "\","
         << "\"status\":\"" << EscapeJson(AggregateActionStatus(results)) << "\","
         << "\"detail\":\"" << EscapeJson(detail) << "\","
         << "\"mappingIds\":[";

  for (std::size_t index = 0; index < mappings.size(); ++index) {
    if (index > 0) {
      stream << ',';
    }
    stream << "\"" << EscapeJson(mappings[index].id) << "\"";
  }

  stream << "],\"results\":[";
  for (std::size_t index = 0; index < results.size(); ++index) {
    if (index > 0) {
      stream << ',';
    }
    stream << ActionExecutionJson(results[index]);
  }
  stream << "]}";
  return stream.str();
}

std::string LiveViewStartJson(const LiveViewStartResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string LiveViewStopJson(const LiveViewStopResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string LiveViewFrameErrorJson(const LiveViewFrameResult& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"recoveryAction\":\"" << EscapeJson(result.recovery_action) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
  return stream.str();
}

std::string LiveViewStatusJson(const LiveViewStatus& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"active\":" << (result.active ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"inactiveReason\":\"" << EscapeJson(result.inactive_reason) << "\","
         << "\"recoveryAction\":\"" << EscapeJson(result.recovery_action) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"cameraIndex\":" << result.camera_index << ','
         << "\"discoverySeconds\":" << result.camera_discovery_seconds
         << '}';
  return stream.str();
}

std::string BridgeOperationJson(const BridgeOperationState& state) {
  std::lock_guard<std::mutex> lock(state.mutex);
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":true,"
         << "\"active\":" << (state.active ? "true" : "false") << ','
         << "\"status\":\"" << (state.active ? "busy" : "idle") << "\","
         << "\"name\":\"" << EscapeJson(state.name) << "\","
         << "\"detail\":\"" << EscapeJson(state.detail) << "\","
         << "\"startedAtUnixMs\":" << state.started_at_unix_ms
         << '}';
  return stream.str();
}

HttpResponse HealthResponse(const ApiServerOptions& options) {
  std::ostringstream body;
  body << '{'
       << "\"ok\":true,"
       << "\"service\":\"camera-bridge\","
       << "\"host\":\"" << EscapeJson(options.host) << "\","
       << "\"port\":" << options.port
       << '}';
  HttpResponse response;
  response.status_code = 200;
  response.status_text = "OK";
  response.body = body.str();
  return response;
}

void AppendDiagnostic(std::vector<BridgeDiagnostic>& diagnostics,
                      std::string step,
                      std::string detail,
                      std::uint32_t error_code = 0) {
  BridgeDiagnostic diagnostic;
  diagnostic.step = std::move(step);
  diagnostic.detail = std::move(detail);
  diagnostic.error_code = error_code;
  diagnostics.push_back(std::move(diagnostic));
}

std::optional<std::string> ExtractJsonString(std::string_view body, std::string_view key) {
  const std::string quoted_key = "\"" + std::string(key) + "\"";
  std::size_t position = body.find(quoted_key);
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  position = body.find(':', position + quoted_key.size());
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  ++position;
  while (position < body.size() && std::isspace(static_cast<unsigned char>(body[position]))) {
    ++position;
  }

  if (position >= body.size() || body[position] != '"') {
    return std::nullopt;
  }
  ++position;

  std::string value;
  bool escaped = false;
  while (position < body.size()) {
    const char current = body[position++];
    if (escaped) {
      switch (current) {
        case '"':
        case '\\':
        case '/':
          value += current;
          break;
        case 'b':
          value += '\b';
          break;
        case 'f':
          value += '\f';
          break;
        case 'n':
          value += '\n';
          break;
        case 'r':
          value += '\r';
          break;
        case 't':
          value += '\t';
          break;
        default:
          value += current;
          break;
      }
      escaped = false;
      continue;
    }

    if (current == '\\') {
      escaped = true;
      continue;
    }

    if (current == '"') {
      return value;
    }

    value += current;
  }

  return std::nullopt;
}

std::optional<int> ExtractJsonInt(std::string_view body, std::string_view key) {
  const std::string quoted_key = "\"" + std::string(key) + "\"";
  std::size_t position = body.find(quoted_key);
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  position = body.find(':', position + quoted_key.size());
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  ++position;
  while (position < body.size() && std::isspace(static_cast<unsigned char>(body[position]))) {
    ++position;
  }

  std::size_t end = position;
  if (end < body.size() && body[end] == '-') {
    ++end;
  }
  while (end < body.size() && std::isdigit(static_cast<unsigned char>(body[end]))) {
    ++end;
  }

  if (end == position) {
    return std::nullopt;
  }

  const std::string token(body.substr(position, end - position));
  char* parse_end = nullptr;
  const long value = std::strtol(token.c_str(), &parse_end, 10);
  if (parse_end == nullptr || *parse_end != '\0') {
    return std::nullopt;
  }

  return static_cast<int>(value);
}

std::optional<bool> ExtractJsonBool(std::string_view body, std::string_view key) {
  const std::string quoted_key = "\"" + std::string(key) + "\"";
  std::size_t position = body.find(quoted_key);
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  position = body.find(':', position + quoted_key.size());
  if (position == std::string_view::npos) {
    return std::nullopt;
  }

  ++position;
  while (position < body.size() && std::isspace(static_cast<unsigned char>(body[position]))) {
    ++position;
  }

  if (body.substr(position, 4) == "true") {
    return true;
  }
  if (body.substr(position, 5) == "false") {
    return false;
  }

  return std::nullopt;
}

bool ReadAll(SocketHandle socket, std::string& buffer, std::size_t required_size) {
  constexpr std::size_t chunk_size = 4096;
  while (buffer.size() < required_size) {
    char chunk[chunk_size];
#ifdef _WIN32
    const int received = recv(socket, chunk, static_cast<int>(sizeof(chunk)), 0);
#else
    const ssize_t received = recv(socket, chunk, sizeof(chunk), 0);
#endif
    if (received <= 0) {
      return false;
    }
    buffer.append(chunk, static_cast<std::size_t>(received));
  }
  return true;
}

std::optional<HttpRequest> ReadRequest(SocketHandle socket) {
  std::string raw_request;
  constexpr std::size_t kMaxHeaderSize = 64 * 1024;

  while (raw_request.find("\r\n\r\n") == std::string::npos) {
    if (raw_request.size() >= kMaxHeaderSize) {
      return std::nullopt;
    }

    char chunk[4096];
#ifdef _WIN32
    const int received = recv(socket, chunk, static_cast<int>(sizeof(chunk)), 0);
#else
    const ssize_t received = recv(socket, chunk, sizeof(chunk), 0);
#endif
    if (received <= 0) {
      return std::nullopt;
    }
    raw_request.append(chunk, static_cast<std::size_t>(received));
  }

  const std::size_t header_end = raw_request.find("\r\n\r\n");
  const std::string headers = raw_request.substr(0, header_end);

  std::istringstream header_stream(headers);
  std::string request_line;
  if (!std::getline(header_stream, request_line)) {
    return std::nullopt;
  }
  if (!request_line.empty() && request_line.back() == '\r') {
    request_line.pop_back();
  }

  std::istringstream request_line_stream(request_line);
  HttpRequest request;
  std::string version;
  if (!(request_line_stream >> request.method >> request.path >> version)) {
    return std::nullopt;
  }
  const std::size_t query_position = request.path.find('?');
  if (query_position != std::string::npos) {
    request.path.resize(query_position);
  }

  std::size_t content_length = 0;
  std::string header_line;
  while (std::getline(header_stream, header_line)) {
    if (!header_line.empty() && header_line.back() == '\r') {
      header_line.pop_back();
    }

    const auto separator = header_line.find(':');
    if (separator == std::string::npos) {
      continue;
    }

    std::string name = header_line.substr(0, separator);
    std::string value = header_line.substr(separator + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
      return static_cast<char>(std::tolower(ch));
    });
    value.erase(value.begin(),
                std::find_if(value.begin(), value.end(), [](unsigned char ch) { return !std::isspace(ch); }));

    if (name == "content-length") {
      content_length = static_cast<std::size_t>(std::strtoul(value.c_str(), nullptr, 10));
    }
  }

  const std::size_t body_start = header_end + 4;
  if (raw_request.size() < body_start + content_length &&
      !ReadAll(socket, raw_request, body_start + content_length)) {
    return std::nullopt;
  }

  request.body = raw_request.substr(body_start, content_length);
  return request;
}

std::string BuildResponseText(const HttpResponse& response) {
  std::ostringstream stream;
  stream << "HTTP/1.1 " << response.status_code << ' ' << response.status_text << "\r\n"
         << "Content-Type: " << response.content_type << "\r\n"
         << "Content-Length: " << response.body.size() << "\r\n"
         << "Connection: close\r\n"
         << "Access-Control-Allow-Origin: *\r\n"
         << "Access-Control-Allow-Headers: Content-Type\r\n"
         << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
         << "\r\n"
         << response.body;
  return stream.str();
}

void WriteResponse(SocketHandle socket, const HttpResponse& response) {
  const std::string text = BuildResponseText(response);
  std::size_t sent_total = 0;
  while (sent_total < text.size()) {
#ifdef _WIN32
    const int sent = send(socket, text.data() + sent_total, static_cast<int>(text.size() - sent_total), 0);
#else
    const ssize_t sent = send(socket, text.data() + sent_total, text.size() - sent_total, 0);
#endif
    if (sent <= 0) {
      return;
    }
    sent_total += static_cast<std::size_t>(sent);
  }
}

HttpResponse JsonResponse(int status_code, std::string status_text, std::string body) {
  HttpResponse response;
  response.status_code = status_code;
  response.status_text = std::move(status_text);
  response.body = std::move(body);
  return response;
}

bool IsConflictStatus(std::string_view status) {
  return status == "disconnected" || status == "inactive" || status == "camera_busy";
}

std::optional<std::string> ReadTextFile(const std::filesystem::path& path) {
  std::ifstream file(path);
  if (!file) {
    return std::nullopt;
  }

  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::optional<std::string> ReadBinaryFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }

  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::string GuessContentType(const std::filesystem::path& path) {
  std::string extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });

  if (extension == ".jpg" || extension == ".jpeg") {
    return "image/jpeg";
  }
  if (extension == ".png") {
    return "image/png";
  }
  if (extension == ".gif") {
    return "image/gif";
  }
  if (extension == ".webp") {
    return "image/webp";
  }
  return "application/octet-stream";
}

void RememberCaptureState(CaptureState& capture_state,
                          std::mutex& capture_mutex,
                          const CaptureResult& result) {
  if (!result.ok) {
    return;
  }

  std::lock_guard<std::mutex> lock(capture_mutex);
  capture_state.has_capture = true;
  capture_state.last_result = result;
}

void PrintInputActionResult(const InputMapping& mapping, const ActionExecutionResult& result) {
  std::cout << "camera-bridge: input mapping " << mapping.id << ' '
            << (result.ok ? "completed" : "failed")
            << " status=" << (result.status.empty() ? "unknown" : result.status);
  if (!result.detail.empty()) {
    std::cout << " detail=" << result.detail;
  }
  if (result.capture_result.ok && !result.capture_result.saved_path.empty()) {
    std::cout << " savedPath=" << result.capture_result.saved_path;
  }
  std::cout << '\n';
}

InputDispatchResult DispatchMappedInput(const ApiServerOptions& options,
                                        std::string input_id,
                                        std::string_view source_label,
                                        std::string operation_name,
                                        std::string operation_detail,
                                        const EdsdkBridge& bridge,
                                        EdsdkLiveViewSession& live_view_session,
                                        CaptureState& capture_state,
                                        BridgeOperationState& operation_state,
                                        std::mutex& capture_mutex,
                                        std::mutex& action_mutex) {
  InputDispatchResult result;
  result.input_id = std::move(input_id);

  InputMappingsConfig config;
  if (!LoadInputMappings(options.input_mappings_path,
                         options.default_output_directory,
                         options.camera_discovery_seconds,
                         config,
                         result.config_error_detail)) {
    result.status = InputDispatchStatus::ConfigError;
    return result;
  }

  result.mappings = FindInputMappings(config, result.input_id);
  if (result.mappings.empty()) {
    result.status = InputDispatchStatus::NotMapped;
    return result;
  }

  result.results.reserve(result.mappings.size());
  {
    std::lock_guard<std::mutex> lock(action_mutex);
    ScopedBridgeOperation operation_scope(
        operation_state, std::move(operation_name), std::move(operation_detail));
    for (const InputMapping& mapping : result.mappings) {
      std::cout << "camera-bridge: " << source_label << ' ' << result.input_id
                << " -> " << DescribeNormalizedAction(mapping.action) << '\n';
      ActionExecutionResult action_result = ExecuteNormalizedAction(
          mapping.action, bridge, live_view_session, [](const BridgeDiagnostic& diagnostic) {
            PrintLiveDiagnostic(diagnostic);
          });
      RememberCaptureState(capture_state, capture_mutex, action_result.capture_result);
      PrintInputActionResult(mapping, action_result);
      result.results.push_back(std::move(action_result));
    }
  }

  result.status = InputDispatchStatus::Executed;
  return result;
}

int TriggerInputResponseStatusCode(const InputDispatchResult& result) {
  if (result.status != InputDispatchStatus::Executed) {
    return 500;
  }

  const bool ok = std::all_of(result.results.begin(), result.results.end(), [](const ActionExecutionResult& entry) {
    return entry.ok;
  });
  if (ok) {
    return 200;
  }

  const bool conflict = std::any_of(result.results.begin(), result.results.end(), [](const ActionExecutionResult& entry) {
    return IsConflictStatus(entry.status);
  });
  return conflict ? 409 : 500;
}

void HandleNativeInputEvent(const NativeInputEvent& event,
                            const ApiServerOptions& options,
                            const EdsdkBridge& bridge,
                            EdsdkLiveViewSession& live_view_session,
                            CaptureState& capture_state,
                            BridgeOperationState& operation_state,
                            std::mutex& capture_mutex,
                            std::mutex& action_mutex) {
  InputDispatchResult result = DispatchMappedInput(options,
                                                   event.input_id,
                                                   event.source_name,
                                                   "native_input",
                                                   event.source_name + " " + event.input_id,
                                                   bridge,
                                                   live_view_session,
                                                   capture_state,
                                                   operation_state,
                                                   capture_mutex,
                                                   action_mutex);
  if (result.status == InputDispatchStatus::ConfigError) {
    std::cerr << "camera-bridge: " << event.source_name
              << " failed to load input mappings: " << result.config_error_detail << '\n';
    return;
  }

  if (result.status == InputDispatchStatus::NotMapped) {
    std::cout << "camera-bridge: " << event.source_name << ' ' << event.input_id
              << " has no enabled mapping\n";
  }
}

CaptureRequest CaptureRequestFromBody(std::string_view body, const ApiServerOptions& options) {
  CaptureRequest request;
  request.output_directory =
      ExtractJsonString(body, "outputDir").value_or(options.default_output_directory);
  request.camera_index = ExtractJsonInt(body, "cameraIndex").value_or(0);
  request.autofocus = ExtractJsonBool(body, "autofocus").value_or(true);
  request.allow_capture_on_autofocus_failure =
      ExtractJsonBool(body, "allowAutofocusFailure").value_or(true);
  request.camera_discovery_seconds =
      ExtractJsonInt(body, "discoverySeconds").value_or(options.camera_discovery_seconds);
  request.autofocus_timeout_seconds =
      ExtractJsonInt(body, "autofocusTimeoutSeconds").value_or(5);
  request.capture_timeout_seconds =
      ExtractJsonInt(body, "captureTimeoutSeconds").value_or(15);
  return request;
}

FocusRequest FocusRequestFromBody(std::string_view body, const ApiServerOptions& options) {
  FocusRequest request;
  request.camera_index = ExtractJsonInt(body, "cameraIndex").value_or(0);
  request.camera_discovery_seconds =
      ExtractJsonInt(body, "discoverySeconds").value_or(options.camera_discovery_seconds);
  request.autofocus_timeout_seconds =
      ExtractJsonInt(body, "autofocusTimeoutSeconds").value_or(5);
  return request;
}

LiveViewStartRequest LiveViewStartRequestFromBody(std::string_view body, const ApiServerOptions& options) {
  LiveViewStartRequest request;
  request.camera_index = ExtractJsonInt(body, "cameraIndex").value_or(0);
  request.camera_discovery_seconds =
      ExtractJsonInt(body, "discoverySeconds").value_or(options.camera_discovery_seconds);
  return request;
}

HttpResponse HandleRequest(const HttpRequest& request,
                           const ApiServerOptions& options,
                           const EdsdkBridge& bridge,
                           EdsdkLiveViewSession& live_view_session,
                           CaptureState& capture_state,
                           BridgeOperationState& operation_state,
                           std::mutex& capture_mutex,
                           std::mutex& action_mutex) {
  if (request.method == "OPTIONS") {
    return JsonResponse(204, "No Content", "");
  }

  if (request.method == "GET" && request.path == "/health") {
    return HealthResponse(options);
  }

  if (request.method == "GET" && request.path == "/camera/operation") {
    return JsonResponse(200, "OK", BridgeOperationJson(operation_state));
  }

  if (request.method == "GET" && request.path == "/input-mappings") {
    InputMappingsConfig config;
    std::string error_detail;
    if (!LoadInputMappings(options.input_mappings_path,
                           options.default_output_directory,
                           options.camera_discovery_seconds,
                           config,
                           error_detail)) {
      return JsonResponse(500,
                          "Internal Server Error",
                          "{\"ok\":false,\"status\":\"error\",\"detail\":\"failed to load input mappings config: " +
                              EscapeJson(error_detail) + "\"}");
    }

    HttpResponse response;
    response.status_code = 200;
    response.status_text = "OK";
    response.content_type = "application/json";
    response.body = InputMappingsConfigJson(config);
    return response;
  }

  if (request.method == "POST" && request.path == "/input/trigger") {
    const std::optional<std::string> input_id = ExtractJsonString(request.body, "input");
    if (!input_id.has_value() || input_id->empty()) {
      return JsonResponse(400,
                          "Bad Request",
                          "{\"ok\":false,\"status\":\"bad_request\",\"detail\":\"input is required\"}");
    }

    InputDispatchResult result = DispatchMappedInput(options,
                                                     *input_id,
                                                     "mapped input",
                                                     "input_trigger",
                                                     "triggering mapped input " + *input_id,
                                                     bridge,
                                                     live_view_session,
                                                     capture_state,
                                                     operation_state,
                                                     capture_mutex,
                                                     action_mutex);

    if (result.status == InputDispatchStatus::ConfigError) {
      return JsonResponse(500,
                          "Internal Server Error",
                          "{\"ok\":false,\"status\":\"error\",\"detail\":\"failed to load input mappings config: " +
                              EscapeJson(result.config_error_detail) + "\"}");
    }

    if (result.status == InputDispatchStatus::NotMapped) {
      return JsonResponse(404,
                          "Not Found",
                          "{\"ok\":false,\"status\":\"not_mapped\",\"detail\":\"no enabled mapping exists for input " +
                              EscapeJson(*input_id) + "\"}");
    }

    const std::string body = TriggerInputJson(*input_id, result.mappings, result.results);
    const int status_code = TriggerInputResponseStatusCode(result);
    if (status_code == 200) {
      return JsonResponse(200, "OK", body);
    }
    if (status_code == 409) {
      return JsonResponse(409, "Conflict", body);
    }

    return JsonResponse(500, "Internal Server Error", body);
  }

  if (request.method == "GET" && request.path == "/camera") {
    std::lock_guard<std::mutex> lock(action_mutex);
    ScopedBridgeOperation operation_scope(operation_state, "camera_probe", "probing connected camera state");
    const DetectionResult result = bridge.probe(true, options.camera_discovery_seconds);
    return JsonResponse(200, "OK", DetectionJson(result));
  }

  if (request.method == "GET" && request.path == "/camera/live-view") {
    std::lock_guard<std::mutex> lock(action_mutex);
    return JsonResponse(200, "OK", LiveViewStatusJson(live_view_session.status()));
  }

  if (request.method == "POST" && request.path == "/camera/live-view/start") {
    LiveViewStartRequest live_view_request = LiveViewStartRequestFromBody(request.body, options);
    live_view_request.diagnostic_callback = [](const BridgeDiagnostic& diagnostic) {
      PrintLiveDiagnostic(diagnostic);
    };

    std::lock_guard<std::mutex> lock(action_mutex);
    ScopedBridgeOperation operation_scope(operation_state, "live_view_start", "starting live view");
    const LiveViewStartResult result = live_view_session.start(live_view_request);
    if (result.ok) {
      return JsonResponse(200, "OK", LiveViewStartJson(result));
    }

    if (IsConflictStatus(result.status)) {
      return JsonResponse(409, "Conflict", LiveViewStartJson(result));
    }

    return JsonResponse(500, "Internal Server Error", LiveViewStartJson(result));
  }

  if (request.method == "GET" && request.path == "/camera/live-view/frame") {
    std::lock_guard<std::mutex> lock(action_mutex);
    ScopedBridgeOperation operation_scope(operation_state, "live_view_frame", "downloading live view frame");
    const LiveViewFrameResult result = live_view_session.download_frame();
    if (result.ok) {
      HttpResponse response;
      response.status_code = 200;
      response.status_text = "OK";
      response.content_type = "image/jpeg";
      response.body.assign(reinterpret_cast<const char*>(result.jpeg_bytes.data()), result.jpeg_bytes.size());
      return response;
    }

    const std::string body = LiveViewFrameErrorJson(result);
    if (result.status == "inactive") {
      return JsonResponse(409, "Conflict", body);
    }

    if (result.status == "warming_up") {
      return JsonResponse(503, "Service Unavailable", body);
    }

    return JsonResponse(500, "Internal Server Error", body);
  }

  if (request.method == "POST" && request.path == "/camera/live-view/stop") {
    std::lock_guard<std::mutex> lock(action_mutex);
    ScopedBridgeOperation operation_scope(operation_state, "live_view_stop", "stopping live view");
    const LiveViewStopResult result = live_view_session.stop();
    if (result.ok) {
      return JsonResponse(200, "OK", LiveViewStopJson(result));
    }

    return JsonResponse(500, "Internal Server Error", LiveViewStopJson(result));
  }

  if (request.method == "GET" && request.path == "/camera/last-capture") {
    std::lock_guard<std::mutex> lock(capture_mutex);
    if (!capture_state.has_capture) {
      return JsonResponse(200, "OK", "{\"ok\":true,\"hasCapture\":false}");
    }

    std::ostringstream body;
    body << '{'
         << "\"ok\":true,"
         << "\"hasCapture\":true,"
         << "\"result\":" << CaptureJson(capture_state.last_result)
         << '}';
    return JsonResponse(200, "OK", body.str());
  }

  if (request.method == "GET" && request.path == "/camera/last-capture/file") {
    std::lock_guard<std::mutex> lock(capture_mutex);
    if (!capture_state.has_capture || capture_state.last_result.saved_path.empty()) {
      return JsonResponse(404,
                          "Not Found",
                          "{\"ok\":false,\"status\":\"missing\",\"detail\":\"no capture file is available yet\"}");
    }

    const std::filesystem::path capture_path = capture_state.last_result.saved_path;
    const std::optional<std::string> file_bytes = ReadBinaryFile(capture_path);
    if (!file_bytes.has_value()) {
      return JsonResponse(404,
                          "Not Found",
                          "{\"ok\":false,\"status\":\"missing\",\"detail\":\"last capture file could not be read\"}");
    }

    HttpResponse response;
    response.status_code = 200;
    response.status_text = "OK";
    response.content_type = GuessContentType(capture_path);
    response.body = *file_bytes;
    return response;
  }

  if (request.method == "POST" && request.path == "/camera/focus") {
    const FocusRequest focus_request = FocusRequestFromBody(request.body, options);
    ActionExecutionResult result;
    {
      std::lock_guard<std::mutex> lock(action_mutex);
      ScopedBridgeOperation operation_scope(operation_state, "focus", "running autofocus");
      result = ExecuteNormalizedAction(FocusActionFromRequest(focus_request),
                                       bridge,
                                       live_view_session,
                                       [](const BridgeDiagnostic& diagnostic) { PrintLiveDiagnostic(diagnostic); });
    }
    if (result.ok) {
      return JsonResponse(200, "OK", FocusJson(result.focus_result));
    }

    if (IsConflictStatus(result.status)) {
      return JsonResponse(409, "Conflict", FocusJson(result.focus_result));
    }

    return JsonResponse(500, "Internal Server Error", FocusJson(result.focus_result));
  }

  if (request.method == "POST" && request.path == "/camera/capture") {
    const CaptureRequest capture_request = CaptureRequestFromBody(request.body, options);
    ActionExecutionResult result;
    {
      std::lock_guard<std::mutex> lock(action_mutex);
      ScopedBridgeOperation operation_scope(operation_state, "capture", "capturing still photo");
      result = ExecuteNormalizedAction(CaptureActionFromRequest(capture_request),
                                       bridge,
                                       live_view_session,
                                       [](const BridgeDiagnostic& diagnostic) { PrintLiveDiagnostic(diagnostic); });
    }
    RememberCaptureState(capture_state, capture_mutex, result.capture_result);

    if (result.ok) {
      return JsonResponse(200, "OK", CaptureJson(result.capture_result));
    }

    if (IsConflictStatus(result.status)) {
      return JsonResponse(409, "Conflict", CaptureJson(result.capture_result));
    }

    return JsonResponse(500, "Internal Server Error", CaptureJson(result.capture_result));
  }

  return JsonResponse(
      404,
      "Not Found",
      "{\"ok\":false,\"status\":\"not_found\",\"detail\":\"unknown endpoint\"}");
}

SocketHandle CreateListenSocket(const ApiServerOptions& options) {
#ifdef _WIN32
  WSADATA wsa_data {};
  if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
    return kInvalidSocket;
  }
#endif

  const SocketHandle listen_socket = socket(AF_INET, SOCK_STREAM, 0);
  if (listen_socket == kInvalidSocket) {
    return kInvalidSocket;
  }

  const int reuse = 1;
  setsockopt(listen_socket, SOL_SOCKET, SO_REUSEADDR,
#ifdef _WIN32
             reinterpret_cast<const char*>(&reuse),
#else
             &reuse,
#endif
             sizeof(reuse));

  sockaddr_in address {};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<std::uint16_t>(options.port));
  if (inet_pton(AF_INET, options.host.c_str(), &address.sin_addr) != 1) {
#ifdef _WIN32
    closesocket(listen_socket);
#else
    close(listen_socket);
#endif
    return kInvalidSocket;
  }

  if (bind(listen_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
#ifdef _WIN32
    closesocket(listen_socket);
#else
    close(listen_socket);
#endif
    return kInvalidSocket;
  }

  if (listen(listen_socket, 16) != 0) {
#ifdef _WIN32
    closesocket(listen_socket);
#else
    close(listen_socket);
#endif
    return kInvalidSocket;
  }

  return listen_socket;
}

std::string SocketErrorDetail(const ApiServerOptions& options) {
  std::ostringstream stream;
  stream << "failed to bind local API server on " << options.host << ':' << options.port;
#ifndef _WIN32
  stream << ": " << std::strerror(errno);
#endif
  return stream.str();
}

}  // namespace

CameraApiServer::CameraApiServer(const EdsdkBridge& bridge) : bridge_(bridge) {}

int CameraApiServer::serve(const ApiServerOptions& options) const {
  g_should_stop.store(false);
  std::signal(SIGINT, HandleSignal);
  std::signal(SIGTERM, HandleSignal);
#ifndef _WIN32
  std::signal(SIGPIPE, SIG_IGN);
#endif

  const SocketHandle listen_socket = CreateListenSocket(options);
  if (listen_socket == kInvalidSocket) {
    std::cerr << SocketErrorDetail(options) << '\n';
    return 1;
  }

  SocketLifetime listen_socket_lifetime(listen_socket);
  EdsdkSdkKeepAlive sdk_keepalive;
  CaptureState capture_state;
  BridgeOperationState operation_state;
  EdsdkLiveViewSession live_view_session;
  std::mutex capture_mutex;
  std::mutex action_mutex;
  std::mutex request_queue_mutex;
  std::mutex client_threads_mutex;
  std::mutex native_input_queue_mutex;
  std::mutex native_input_throttle_mutex;
  std::condition_variable request_queue_condition;
  std::deque<std::shared_ptr<PendingRequest>> request_queue;
  std::deque<NativeInputEvent> native_input_queue;
  std::vector<std::thread> client_threads;
  std::atomic<bool> accept_loop_failed {false};
  std::unique_ptr<NativeInputListener> native_input_listener;
  NativeInputThrottleState native_input_throttle_state;

  std::cout << "camera-bridge: serving local API on http://" << options.host << ':' << options.port << '\n';
  std::cout << "camera-bridge: default capture directory " << options.default_output_directory << '\n';
  std::cout << "camera-bridge: input mappings path " << options.input_mappings_path << '\n';
  const SdkSessionResult sdk_result = sdk_keepalive.start();
  std::cout << "camera-bridge: sdk keepalive status " << sdk_result.status << '\n';
  std::cout << "camera-bridge: sdk keepalive detail " << sdk_result.detail << '\n';

  if (options.native_input_source != NativeInputSource::Disabled) {
    std::cout << "camera-bridge: requested native input source "
              << DescribeNativeInputSource(options.native_input_source) << '\n';
    native_input_listener = CreateNativeInputListener(
        options.native_input_source,
        [&](NativeInputEvent event) {
          constexpr std::uint64_t kNativeInputCooldownMs = 2500;
          const std::uint64_t now_ms = CurrentUnixTimeMs();
          {
            std::lock_guard<std::mutex> throttle_lock(native_input_throttle_mutex);
            if (ShouldThrottleNativeInput(native_input_throttle_state,
                                          event.input_id,
                                          now_ms,
                                          kNativeInputCooldownMs)) {
              std::cout << "camera-bridge: dropping native input " << event.input_id
                        << ": cooldown is active\n";
              return;
            }
          }

          std::lock_guard<std::mutex> lock(native_input_queue_mutex);
          if (!native_input_queue.empty()) {
            std::cout << "camera-bridge: dropping native input " << event.input_id
                      << ": another native input is already queued\n";
            return;
          }
          if (IsBridgeOperationActive(operation_state)) {
            std::cout << "camera-bridge: dropping native input " << event.input_id
                      << ": bridge is busy\n";
            return;
          }
          native_input_queue.push_back(std::move(event));
        },
        [](std::string line) {
          std::cout << line << '\n';
        });
    if (native_input_listener == nullptr) {
      std::cerr << "camera-bridge: failed to create native input listener\n";
      return 1;
    }

    std::string error_detail;
    if (!native_input_listener->start(error_detail)) {
      std::cerr << "camera-bridge: failed to start native input source "
                << DescribeNativeInputSource(options.native_input_source)
                << ": " << error_detail << '\n';
      return 1;
    }
  }

  std::thread accept_thread([&]() {
    while (!g_should_stop.load()) {
      fd_set read_set;
      FD_ZERO(&read_set);
      FD_SET(listen_socket, &read_set);

      timeval timeout {};
      timeout.tv_sec = 0;
      timeout.tv_usec = 100000;

      const int ready = select(static_cast<int>(listen_socket) + 1, &read_set, nullptr, nullptr, &timeout);
      if (ready < 0) {
        if (errno == EINTR) {
          continue;
        }
        std::cerr << "camera-bridge: local API select failed\n";
        accept_loop_failed.store(true);
        g_should_stop.store(true);
        request_queue_condition.notify_all();
        return;
      }

      if (ready == 0 || !FD_ISSET(listen_socket, &read_set)) {
        continue;
      }

      sockaddr_in client_address {};
#ifdef _WIN32
      int client_length = sizeof(client_address);
#else
      socklen_t client_length = sizeof(client_address);
#endif
      const SocketHandle client_socket =
          accept(listen_socket, reinterpret_cast<sockaddr*>(&client_address), &client_length);
      if (client_socket == kInvalidSocket) {
        continue;
      }

      std::lock_guard<std::mutex> client_lock(client_threads_mutex);
      client_threads.emplace_back([&,
                                   client_socket]() {
        SocketLifetime client_socket_lifetime(client_socket);
        const auto request = ReadRequest(client_socket);
        if (!request.has_value()) {
          WriteResponse(client_socket,
                        JsonResponse(400,
                                     "Bad Request",
                                     "{\"ok\":false,\"status\":\"bad_request\",\"detail\":\"malformed request\"}"));
          return;
        }

        if (request->method == "GET" && request->path == "/health") {
          WriteResponse(client_socket, HealthResponse(options));
          return;
        }

        if (request->method == "GET" && request->path == "/camera/operation") {
          WriteResponse(client_socket, JsonResponse(200, "OK", BridgeOperationJson(operation_state)));
          return;
        }

        auto pending_request = std::make_shared<PendingRequest>();
        pending_request->request = *request;
        {
          std::lock_guard<std::mutex> lock(request_queue_mutex);
          request_queue.push_back(pending_request);
        }
        request_queue_condition.notify_one();

        std::unique_lock<std::mutex> pending_lock(pending_request->mutex);
        pending_request->condition.wait(pending_lock, [&]() {
          return pending_request->completed || g_should_stop.load();
        });

        if (pending_request->completed) {
          WriteResponse(client_socket, pending_request->response);
        }
      });
    }
  });

  while (!g_should_stop.load()) {
    std::shared_ptr<PendingRequest> pending_request;
    {
      std::unique_lock<std::mutex> lock(request_queue_mutex);
      if (request_queue.empty()) {
        request_queue_condition.wait_for(lock, std::chrono::milliseconds(20));
      }
      if (!request_queue.empty()) {
        pending_request = request_queue.front();
        request_queue.pop_front();
      }
    }

    PumpHostEvents(0.02);

    if (pending_request != nullptr) {
      HttpResponse response = HandleRequest(
          pending_request->request,
          options,
          bridge_,
          live_view_session,
          capture_state,
          operation_state,
          capture_mutex,
          action_mutex);
      {
        std::lock_guard<std::mutex> lock(pending_request->mutex);
        pending_request->response = std::move(response);
        pending_request->completed = true;
      }
      pending_request->condition.notify_one();
      continue;
    }

    NativeInputEvent native_input_event;
    bool has_native_input_event = false;
    {
      std::lock_guard<std::mutex> lock(native_input_queue_mutex);
      if (!native_input_queue.empty()) {
        native_input_event = std::move(native_input_queue.front());
        native_input_queue.pop_front();
        has_native_input_event = true;
      }
    }

    if (!has_native_input_event) {
      continue;
    }

    HandleNativeInputEvent(native_input_event,
                           options,
                           bridge_,
                           live_view_session,
                           capture_state,
                           operation_state,
                           capture_mutex,
                           action_mutex);
  }

  request_queue_condition.notify_all();
  if (accept_thread.joinable()) {
    accept_thread.join();
  }
  {
    std::lock_guard<std::mutex> client_lock(client_threads_mutex);
    for (std::thread& client_thread : client_threads) {
      if (client_thread.joinable()) {
        client_thread.join();
      }
    }
  }
  if (native_input_listener != nullptr) {
    native_input_listener->stop();
  }

  std::cout << "camera-bridge: stopping local API server\n";
  return accept_loop_failed.load() ? 1 : 0;
}
