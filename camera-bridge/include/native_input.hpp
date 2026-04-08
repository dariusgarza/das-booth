#pragma once

#include <functional>
#include <memory>
#include <string>

enum class NativeInputSource {
  Disabled,
  Hid,
};

struct NativeInputEvent {
  std::string source_name = "native_input";
  std::string input_id;
  std::string detail;
};

using NativeInputEventCallback = std::function<void(NativeInputEvent)>;
using NativeInputLogCallback = std::function<void(std::string)>;

class NativeInputListener {
 public:
  virtual ~NativeInputListener() = default;

  virtual bool start(std::string& error_detail) = 0;
  virtual void stop() = 0;
};

std::string DescribeNativeInputSource(NativeInputSource source);

std::unique_ptr<NativeInputListener> CreateNativeInputListener(
    NativeInputSource source,
    NativeInputEventCallback event_callback,
    NativeInputLogCallback log_callback);
