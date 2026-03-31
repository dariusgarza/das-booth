#include "normalized_actions.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <utility>

namespace {

struct JsonValue {
  enum class Type {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
  };

  Type type = Type::Null;
  bool bool_value = false;
  double number_value = 0.0;
  std::string string_value;
  std::vector<JsonValue> array_values;
  std::vector<std::pair<std::string, JsonValue>> object_values;
};

class JsonParser {
 public:
  explicit JsonParser(std::string_view input) : input_(input) {}

  bool Parse(JsonValue& value, std::string& error_detail) {
    SkipWhitespace();
    if (!ParseValue(value, error_detail)) {
      return false;
    }

    SkipWhitespace();
    if (position_ != input_.size()) {
      error_detail = "unexpected trailing content in input mappings file";
      return false;
    }

    return true;
  }

 private:
  bool ParseValue(JsonValue& value, std::string& error_detail) {
    if (position_ >= input_.size()) {
      error_detail = "unexpected end of input";
      return false;
    }

    const char current = input_[position_];
    if (current == '{') {
      return ParseObject(value, error_detail);
    }
    if (current == '[') {
      return ParseArray(value, error_detail);
    }
    if (current == '"') {
      value.type = JsonValue::Type::String;
      return ParseString(value.string_value, error_detail);
    }
    if (current == '-' || std::isdigit(static_cast<unsigned char>(current))) {
      value.type = JsonValue::Type::Number;
      return ParseNumber(value.number_value, error_detail);
    }
    if (MatchKeyword("true")) {
      value.type = JsonValue::Type::Bool;
      value.bool_value = true;
      return true;
    }
    if (MatchKeyword("false")) {
      value.type = JsonValue::Type::Bool;
      value.bool_value = false;
      return true;
    }
    if (MatchKeyword("null")) {
      value.type = JsonValue::Type::Null;
      return true;
    }

    error_detail = "unexpected token in input mappings file";
    return false;
  }

  bool ParseObject(JsonValue& value, std::string& error_detail) {
    if (!Consume('{')) {
      error_detail = "expected object";
      return false;
    }

    value.type = JsonValue::Type::Object;
    value.object_values.clear();
    SkipWhitespace();
    if (Consume('}')) {
      return true;
    }

    while (position_ < input_.size()) {
      std::string key;
      if (!ParseString(key, error_detail)) {
        return false;
      }

      SkipWhitespace();
      if (!Consume(':')) {
        error_detail = "expected ':' after object key";
        return false;
      }

      SkipWhitespace();
      JsonValue child;
      if (!ParseValue(child, error_detail)) {
        return false;
      }
      value.object_values.emplace_back(std::move(key), std::move(child));

      SkipWhitespace();
      if (Consume('}')) {
        return true;
      }
      if (!Consume(',')) {
        error_detail = "expected ',' or '}' in object";
        return false;
      }
      SkipWhitespace();
    }

    error_detail = "unterminated object";
    return false;
  }

  bool ParseArray(JsonValue& value, std::string& error_detail) {
    if (!Consume('[')) {
      error_detail = "expected array";
      return false;
    }

    value.type = JsonValue::Type::Array;
    value.array_values.clear();
    SkipWhitespace();
    if (Consume(']')) {
      return true;
    }

    while (position_ < input_.size()) {
      JsonValue child;
      if (!ParseValue(child, error_detail)) {
        return false;
      }
      value.array_values.push_back(std::move(child));

      SkipWhitespace();
      if (Consume(']')) {
        return true;
      }
      if (!Consume(',')) {
        error_detail = "expected ',' or ']' in array";
        return false;
      }
      SkipWhitespace();
    }

    error_detail = "unterminated array";
    return false;
  }

  bool ParseString(std::string& value, std::string& error_detail) {
    if (!Consume('"')) {
      error_detail = "expected string";
      return false;
    }

    value.clear();
    while (position_ < input_.size()) {
      const char current = input_[position_++];
      if (current == '"') {
        return true;
      }
      if (current != '\\') {
        value += current;
        continue;
      }

      if (position_ >= input_.size()) {
        error_detail = "unterminated escape sequence in string";
        return false;
      }

      const char escaped = input_[position_++];
      switch (escaped) {
        case '"':
        case '\\':
        case '/':
          value += escaped;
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
        case 'u':
          error_detail = "unicode escapes are not supported in input mappings file";
          return false;
        default:
          error_detail = "invalid escape sequence in string";
          return false;
      }
    }

    error_detail = "unterminated string";
    return false;
  }

  bool ParseNumber(double& value, std::string& error_detail) {
    const std::size_t start = position_;
    if (input_[position_] == '-') {
      ++position_;
    }

    bool saw_digit = false;
    while (position_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[position_]))) {
      saw_digit = true;
      ++position_;
    }

    if (position_ < input_.size() && input_[position_] == '.') {
      ++position_;
      while (position_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[position_]))) {
        saw_digit = true;
        ++position_;
      }
    }

    if (!saw_digit) {
      error_detail = "invalid number in input mappings file";
      return false;
    }

    const std::string token(input_.substr(start, position_ - start));
    char* parse_end = nullptr;
    value = std::strtod(token.c_str(), &parse_end);
    if (parse_end == nullptr || *parse_end != '\0') {
      error_detail = "invalid number in input mappings file";
      return false;
    }

    return true;
  }

  void SkipWhitespace() {
    while (position_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[position_]))) {
      ++position_;
    }
  }

  bool Consume(char expected) {
    if (position_ >= input_.size() || input_[position_] != expected) {
      return false;
    }

    ++position_;
    return true;
  }

  bool MatchKeyword(std::string_view keyword) {
    if (input_.substr(position_, keyword.size()) != keyword) {
      return false;
    }

    position_ += keyword.size();
    return true;
  }

  std::string_view input_;
  std::size_t position_ = 0;
};

const JsonValue* FindObjectValue(const JsonValue& object, std::string_view key) {
  if (object.type != JsonValue::Type::Object) {
    return nullptr;
  }

  for (const auto& entry : object.object_values) {
    if (entry.first == key) {
      return &entry.second;
    }
  }

  return nullptr;
}

std::optional<std::string> JsonStringField(const JsonValue& object, std::string_view key) {
  const JsonValue* value = FindObjectValue(object, key);
  if (value == nullptr || value->type != JsonValue::Type::String) {
    return std::nullopt;
  }
  return value->string_value;
}

std::optional<bool> JsonBoolField(const JsonValue& object, std::string_view key) {
  const JsonValue* value = FindObjectValue(object, key);
  if (value == nullptr || value->type != JsonValue::Type::Bool) {
    return std::nullopt;
  }
  return value->bool_value;
}

std::optional<int> JsonIntField(const JsonValue& object, std::string_view key) {
  const JsonValue* value = FindObjectValue(object, key);
  if (value == nullptr || value->type != JsonValue::Type::Number) {
    return std::nullopt;
  }

  if (!std::isfinite(value->number_value)) {
    return std::nullopt;
  }
  const double rounded = std::round(value->number_value);
  if (std::fabs(value->number_value - rounded) > 0.000001) {
    return std::nullopt;
  }

  return static_cast<int>(rounded);
}

bool ParseActionType(std::string_view value, NormalizedActionType& type) {
  if (value == "CAPTURE") {
    type = NormalizedActionType::Capture;
    return true;
  }
  if (value == "FOCUS") {
    type = NormalizedActionType::Focus;
    return true;
  }
  if (value == "COUNTDOWN_START") {
    type = NormalizedActionType::CountdownStart;
    return true;
  }

  type = NormalizedActionType::Unknown;
  return false;
}

NormalizedAction ActionWithDefaults(std::string_view default_output_directory, int default_discovery_seconds) {
  NormalizedAction action;
  action.output_directory = std::string(default_output_directory);
  action.discovery_seconds = default_discovery_seconds;
  return action;
}

bool ParseAction(const JsonValue& value,
                 std::string_view default_output_directory,
                 int default_discovery_seconds,
                 NormalizedAction& action,
                 std::string& error_detail) {
  action = ActionWithDefaults(default_output_directory, default_discovery_seconds);

  if (value.type == JsonValue::Type::String) {
    if (!ParseActionType(value.string_value, action.type)) {
      error_detail = "mapping action type is not recognized";
      return false;
    }
    return true;
  }

  if (value.type != JsonValue::Type::Object) {
    error_detail = "mapping action must be a string or object";
    return false;
  }

  const std::optional<std::string> type_name = JsonStringField(value, "type");
  if (!type_name.has_value() || !ParseActionType(*type_name, action.type)) {
    error_detail = "mapping action.type is missing or not recognized";
    return false;
  }

  action.camera_index = JsonIntField(value, "cameraIndex").value_or(0);
  action.output_directory =
      JsonStringField(value, "outputDir").value_or(std::string(default_output_directory));
  action.autofocus = JsonBoolField(value, "autofocus").value_or(true);
  action.allow_capture_on_autofocus_failure =
      JsonBoolField(value, "allowAutofocusFailure").value_or(true);
  action.discovery_seconds = JsonIntField(value, "discoverySeconds").value_or(default_discovery_seconds);
  action.autofocus_timeout_seconds = JsonIntField(value, "autofocusTimeoutSeconds").value_or(5);
  action.capture_timeout_seconds = JsonIntField(value, "captureTimeoutSeconds").value_or(15);
  return true;
}

std::string MappingIdentifier(const InputMapping& mapping, std::size_t index) {
  if (!mapping.id.empty()) {
    return mapping.id;
  }

  std::ostringstream stream;
  stream << "mapping-" << (index + 1) << '-' << mapping.input << '-' << NormalizedActionTypeName(mapping.action.type);
  return stream.str();
}

std::string ActionJson(const NormalizedAction& action) {
  std::ostringstream stream;
  stream << '{' << "\"type\":\"" << EscapeJsonString(NormalizedActionTypeName(action.type)) << "\"";

  if (action.type == NormalizedActionType::Capture) {
    stream << ','
           << "\"cameraIndex\":" << action.camera_index << ','
           << "\"outputDir\":\"" << EscapeJsonString(action.output_directory) << "\","
           << "\"autofocus\":" << (action.autofocus ? "true" : "false") << ','
           << "\"allowAutofocusFailure\":"
           << (action.allow_capture_on_autofocus_failure ? "true" : "false") << ','
           << "\"discoverySeconds\":" << action.discovery_seconds << ','
           << "\"autofocusTimeoutSeconds\":" << action.autofocus_timeout_seconds << ','
           << "\"captureTimeoutSeconds\":" << action.capture_timeout_seconds;
  } else if (action.type == NormalizedActionType::Focus) {
    stream << ','
           << "\"cameraIndex\":" << action.camera_index << ','
           << "\"discoverySeconds\":" << action.discovery_seconds << ','
           << "\"autofocusTimeoutSeconds\":" << action.autofocus_timeout_seconds;
  }

  stream << '}';
  return stream.str();
}

}  // namespace

std::string EscapeJsonString(std::string_view input) {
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

std::string NormalizedActionTypeName(NormalizedActionType type) {
  switch (type) {
    case NormalizedActionType::Capture:
      return "CAPTURE";
    case NormalizedActionType::Focus:
      return "FOCUS";
    case NormalizedActionType::CountdownStart:
      return "COUNTDOWN_START";
    case NormalizedActionType::Unknown:
    default:
      return "UNKNOWN";
  }
}

std::string DescribeNormalizedAction(const NormalizedAction& action) {
  std::ostringstream stream;
  stream << NormalizedActionTypeName(action.type);
  if (action.type == NormalizedActionType::Capture) {
    stream << " camera=" << action.camera_index
           << " outputDir=" << action.output_directory
           << " autofocus=" << (action.autofocus ? "true" : "false");
  } else if (action.type == NormalizedActionType::Focus) {
    stream << " camera=" << action.camera_index;
  }
  return stream.str();
}

bool LoadInputMappings(const std::filesystem::path& path,
                       std::string_view default_output_directory,
                       int default_discovery_seconds,
                       InputMappingsConfig& config,
                       std::string& error_detail) {
  std::ifstream file(path);
  if (!file.is_open()) {
    error_detail = "failed to open input mappings config";
    return false;
  }

  std::ostringstream buffer;
  buffer << file.rdbuf();

  const std::string contents = buffer.str();
  JsonParser parser(contents);
  JsonValue root;
  if (!parser.Parse(root, error_detail)) {
    return false;
  }

  if (root.type != JsonValue::Type::Object) {
    error_detail = "input mappings config root must be an object";
    return false;
  }

  config = InputMappingsConfig();
  config.version = JsonIntField(root, "version").value_or(2);

  const JsonValue* mappings_value = FindObjectValue(root, "mappings");
  if (mappings_value == nullptr || mappings_value->type != JsonValue::Type::Array) {
    error_detail = "input mappings config requires a mappings array";
    return false;
  }

  config.mappings.clear();
  for (std::size_t index = 0; index < mappings_value->array_values.size(); ++index) {
    const JsonValue& entry = mappings_value->array_values[index];
    if (entry.type != JsonValue::Type::Object) {
      error_detail = "mapping entries must be objects";
      return false;
    }

    InputMapping mapping;
    mapping.input = JsonStringField(entry, "input").value_or("");
    if (mapping.input.empty()) {
      error_detail = "mapping input is required";
      return false;
    }
    mapping.id = JsonStringField(entry, "id").value_or("");
    mapping.source = JsonStringField(entry, "source").value_or("");
    mapping.enabled = JsonBoolField(entry, "enabled").value_or(true);

    const JsonValue* action_value = FindObjectValue(entry, "action");
    if (action_value == nullptr) {
      error_detail = "mapping action is required";
      return false;
    }
    if (!ParseAction(*action_value,
                     default_output_directory,
                     default_discovery_seconds,
                     mapping.action,
                     error_detail)) {
      return false;
    }

    mapping.id = MappingIdentifier(mapping, index);
    config.mappings.push_back(std::move(mapping));
  }

  return true;
}

std::string InputMappingsConfigJson(const InputMappingsConfig& config) {
  std::ostringstream stream;
  stream << '{'
         << "\"ok\":true,"
         << "\"version\":" << config.version << ','
         << "\"supportedActions\":[\"CAPTURE\",\"FOCUS\",\"COUNTDOWN_START\"],"
         << "\"mappings\":[";

  for (std::size_t index = 0; index < config.mappings.size(); ++index) {
    const InputMapping& mapping = config.mappings[index];
    if (index > 0) {
      stream << ',';
    }
    stream << '{'
           << "\"id\":\"" << EscapeJsonString(mapping.id) << "\","
           << "\"input\":\"" << EscapeJsonString(mapping.input) << "\","
           << "\"source\":\"" << EscapeJsonString(mapping.source) << "\","
           << "\"enabled\":" << (mapping.enabled ? "true" : "false") << ','
           << "\"action\":" << ActionJson(mapping.action)
           << '}';
  }

  stream << "]}";
  return stream.str();
}

std::vector<InputMapping> FindInputMappings(const InputMappingsConfig& config, std::string_view input) {
  std::vector<InputMapping> matches;
  for (const InputMapping& mapping : config.mappings) {
    if (mapping.enabled && mapping.input == input) {
      matches.push_back(mapping);
    }
  }
  return matches;
}

NormalizedAction CaptureActionFromRequest(const CaptureRequest& request) {
  NormalizedAction action;
  action.type = NormalizedActionType::Capture;
  action.camera_index = request.camera_index;
  action.output_directory = request.output_directory;
  action.autofocus = request.autofocus;
  action.allow_capture_on_autofocus_failure = request.allow_capture_on_autofocus_failure;
  action.discovery_seconds = request.camera_discovery_seconds;
  action.autofocus_timeout_seconds = request.autofocus_timeout_seconds;
  action.capture_timeout_seconds = request.capture_timeout_seconds;
  return action;
}

NormalizedAction FocusActionFromRequest(const FocusRequest& request) {
  NormalizedAction action;
  action.type = NormalizedActionType::Focus;
  action.camera_index = request.camera_index;
  action.discovery_seconds = request.camera_discovery_seconds;
  action.autofocus_timeout_seconds = request.autofocus_timeout_seconds;
  return action;
}

ActionExecutionResult ExecuteNormalizedAction(
    const NormalizedAction& action,
    const EdsdkBridge& bridge,
    EdsdkLiveViewSession& live_view_session,
    const std::function<void(const BridgeDiagnostic&)>& diagnostic_callback) {
  ActionExecutionResult execution;
  execution.action = action;

  if (action.type == NormalizedActionType::Focus) {
    FocusRequest request;
    request.camera_index = action.camera_index;
    request.camera_discovery_seconds = action.discovery_seconds;
    request.autofocus_timeout_seconds = action.autofocus_timeout_seconds;
    request.diagnostic_callback = diagnostic_callback;

    const LiveViewStatus live_view_status = live_view_session.status();
    execution.focus_result = live_view_status.active ? live_view_session.focus_camera(request)
                                                     : bridge.focus_camera(request);
    execution.ok = execution.focus_result.ok;
    execution.status = execution.focus_result.status;
    execution.detail = execution.focus_result.detail;
    return execution;
  }

  if (action.type == NormalizedActionType::Capture) {
    CaptureRequest request;
    request.output_directory = action.output_directory;
    request.camera_index = action.camera_index;
    request.autofocus = action.autofocus;
    request.allow_capture_on_autofocus_failure = action.allow_capture_on_autofocus_failure;
    request.camera_discovery_seconds = action.discovery_seconds;
    request.autofocus_timeout_seconds = action.autofocus_timeout_seconds;
    request.capture_timeout_seconds = action.capture_timeout_seconds;
    request.diagnostic_callback = diagnostic_callback;

    const LiveViewStatus live_view_status = live_view_session.status();
    if (live_view_status.active) {
      const LiveViewStopResult stop_result = live_view_session.stop();
      if (!stop_result.ok) {
        execution.ok = false;
        execution.status = "error";
        execution.detail = "failed to stop live view before still capture: " + stop_result.detail;
        execution.capture_result.ok = false;
        execution.capture_result.status = execution.status;
        execution.capture_result.detail = execution.detail;
        execution.capture_result.diagnostics = stop_result.diagnostics;
        return execution;
      }

      execution.capture_result = bridge.capture_photo(request);
      BridgeDiagnostic capture_after_stop;
      capture_after_stop.step = "LiveView";
      capture_after_stop.detail = "captured after stopping the active live view session";
      execution.capture_result.diagnostics.push_back(std::move(capture_after_stop));

      LiveViewStartRequest restart_request;
      restart_request.camera_index = live_view_status.camera_index;
      restart_request.camera_discovery_seconds = live_view_status.camera_discovery_seconds;
      restart_request.diagnostic_callback = diagnostic_callback;
      const LiveViewStartResult restart_result = live_view_session.start(restart_request);
      BridgeDiagnostic restart_diagnostic;
      restart_diagnostic.step = "LiveView";
      if (restart_result.ok) {
        restart_diagnostic.detail = "restarted live view after still capture";
      } else {
        restart_diagnostic.detail = "failed to restart live view after still capture: " + restart_result.detail;
        if (execution.capture_result.detail.empty()) {
          execution.capture_result.detail = restart_result.detail;
        } else {
          execution.capture_result.detail += " (live view restart failed: " + restart_result.detail + ")";
        }
      }
      execution.capture_result.diagnostics.push_back(std::move(restart_diagnostic));
    } else {
      execution.capture_result = bridge.capture_photo(request);
    }

    execution.ok = execution.capture_result.ok;
    execution.status = execution.capture_result.status;
    execution.detail = execution.capture_result.detail;
    return execution;
  }

  execution.ok = false;
  execution.status = "unsupported_action";
  execution.detail = "normalized action is not implemented yet";
  return execution;
}
