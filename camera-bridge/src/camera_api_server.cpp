#include "camera_api_server.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "edsdk_bridge.hpp"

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
         << "\"savedPath\":\"" << EscapeJson(result.saved_path) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"diagnostics\":" << DiagnosticsJson(result.diagnostics)
         << '}';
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

std::string LiveViewStatusJson(const LiveViewStatus& result) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":" << (result.ok ? "true" : "false") << ','
         << "\"active\":" << (result.active ? "true" : "false") << ','
         << "\"status\":\"" << EscapeJson(result.status) << "\","
         << "\"detail\":\"" << EscapeJson(result.detail) << "\","
         << "\"camera\":" << CameraJson(result.camera) << ','
         << "\"cameraIndex\":" << result.camera_index << ','
         << "\"discoverySeconds\":" << result.camera_discovery_seconds
         << '}';
  return stream.str();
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
                           std::mutex& capture_mutex) {
  if (request.method == "OPTIONS") {
    return JsonResponse(204, "No Content", "");
  }

  if (request.method == "GET" && request.path == "/health") {
    std::ostringstream body;
    body << '{'
         << "\"ok\":true,"
         << "\"service\":\"camera-bridge\","
         << "\"host\":\"" << EscapeJson(options.host) << "\","
         << "\"port\":" << options.port
         << '}';
    return JsonResponse(200, "OK", body.str());
  }

  if (request.method == "GET" && request.path == "/camera") {
    const DetectionResult result = bridge.probe(true, options.camera_discovery_seconds);
    return JsonResponse(200, "OK", DetectionJson(result));
  }

  if (request.method == "GET" && request.path == "/camera/live-view") {
    return JsonResponse(200, "OK", LiveViewStatusJson(live_view_session.status()));
  }

  if (request.method == "POST" && request.path == "/camera/live-view/start") {
    LiveViewStartRequest live_view_request = LiveViewStartRequestFromBody(request.body, options);
    live_view_request.diagnostic_callback = [](const BridgeDiagnostic& diagnostic) {
      PrintLiveDiagnostic(diagnostic);
    };

    const LiveViewStartResult result = live_view_session.start(live_view_request);
    if (result.ok) {
      return JsonResponse(200, "OK", LiveViewStartJson(result));
    }

    if (result.status == "disconnected") {
      return JsonResponse(409, "Conflict", LiveViewStartJson(result));
    }

    return JsonResponse(500, "Internal Server Error", LiveViewStartJson(result));
  }

  if (request.method == "GET" && request.path == "/camera/live-view/frame") {
    const LiveViewFrameResult result = live_view_session.download_frame();
    if (result.ok) {
      HttpResponse response;
      response.status_code = 200;
      response.status_text = "OK";
      response.content_type = "image/jpeg";
      response.body.assign(reinterpret_cast<const char*>(result.jpeg_bytes.data()), result.jpeg_bytes.size());
      return response;
    }

    if (result.status == "inactive") {
      return JsonResponse(409,
                          "Conflict",
                          "{\"ok\":false,\"status\":\"inactive\",\"detail\":\"live view is not active\"}");
    }

    if (result.status == "warming_up") {
      return JsonResponse(503,
                          "Service Unavailable",
                          "{\"ok\":false,\"status\":\"warming_up\",\"detail\":\"live view frame not ready yet\"}");
    }

    return JsonResponse(500,
                        "Internal Server Error",
                        "{\"ok\":false,\"status\":\"error\",\"detail\":\"failed to download live view frame\"}");
  }

  if (request.method == "POST" && request.path == "/camera/live-view/stop") {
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

  if (request.method == "POST" && request.path == "/camera/capture") {
    CaptureRequest capture_request = CaptureRequestFromBody(request.body, options);
    capture_request.diagnostic_callback = [](const BridgeDiagnostic& diagnostic) {
      PrintLiveDiagnostic(diagnostic);
    };
    const LiveViewStatus live_view_status = live_view_session.status();
    CaptureResult result = live_view_status.active ? live_view_session.capture_photo(capture_request)
                                                   : bridge.capture_photo(capture_request);
    if (live_view_status.active) {
      AppendDiagnostic(result.diagnostics, "LiveView", "captured using the active live view session");
    }

    if (result.ok) {
      std::lock_guard<std::mutex> lock(capture_mutex);
      capture_state.has_capture = true;
      capture_state.last_result = result;
    }

    if (result.ok) {
      return JsonResponse(200, "OK", CaptureJson(result));
    }

    if (result.status == "disconnected") {
      return JsonResponse(409, "Conflict", CaptureJson(result));
    }

    return JsonResponse(500, "Internal Server Error", CaptureJson(result));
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

  const SocketHandle listen_socket = CreateListenSocket(options);
  if (listen_socket == kInvalidSocket) {
    std::cerr << SocketErrorDetail(options) << '\n';
    return 1;
  }

  SocketLifetime listen_socket_lifetime(listen_socket);
  CaptureState capture_state;
  EdsdkLiveViewSession live_view_session;
  std::mutex capture_mutex;

  std::cout << "camera-bridge: serving local API on http://" << options.host << ':' << options.port << '\n';
  std::cout << "camera-bridge: default capture directory " << options.default_output_directory << '\n';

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
      return 1;
    }

    PumpHostEvents(0.01);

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

    SocketLifetime client_socket_lifetime(client_socket);
    const auto request = ReadRequest(client_socket);
    if (!request.has_value()) {
      WriteResponse(client_socket,
                    JsonResponse(400,
                                 "Bad Request",
                                 "{\"ok\":false,\"status\":\"bad_request\",\"detail\":\"malformed request\"}"));
      continue;
    }

    const HttpResponse response = HandleRequest(
        *request, options, bridge_, live_view_session, capture_state, capture_mutex);
    WriteResponse(client_socket, response);
  }

  std::cout << "camera-bridge: stopping local API server\n";
  return 0;
}
