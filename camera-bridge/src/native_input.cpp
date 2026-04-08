#include "native_input.hpp"

#include <memory>
#include <utility>

namespace {

class UnsupportedNativeInputListener final : public NativeInputListener {
 public:
  explicit UnsupportedNativeInputListener(std::string reason) : reason_(std::move(reason)) {}

  bool start(std::string& error_detail) override {
    error_detail = reason_;
    return false;
  }

  void stop() override {}

 private:
  std::string reason_;
};

}  // namespace

#ifdef __APPLE__
std::unique_ptr<NativeInputListener> CreateMacosHidInputListener(
    NativeInputEventCallback event_callback,
    NativeInputLogCallback log_callback);
#endif

std::string DescribeNativeInputSource(NativeInputSource source) {
  switch (source) {
    case NativeInputSource::Disabled:
      return "disabled";
    case NativeInputSource::Hid:
      return "hid";
  }

  return "unknown";
}

std::unique_ptr<NativeInputListener> CreateNativeInputListener(
    NativeInputSource source,
    NativeInputEventCallback event_callback,
    NativeInputLogCallback log_callback) {
  switch (source) {
    case NativeInputSource::Disabled:
      return nullptr;
    case NativeInputSource::Hid:
#ifdef __APPLE__
      return CreateMacosHidInputListener(std::move(event_callback), std::move(log_callback));
#else
      return std::make_unique<UnsupportedNativeInputListener>(
          "HID input is only implemented on macOS");
#endif
  }

  return std::make_unique<UnsupportedNativeInputListener>("unknown native input source");
}
