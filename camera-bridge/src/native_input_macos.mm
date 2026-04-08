#include "native_input.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <mach/mach_error.h>

#include <cstdint>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>

namespace {

constexpr std::size_t kDeviceNameBufferSize = 256;

std::uint64_t UsageKey(std::uint32_t usage_page, std::uint32_t usage) {
  return (static_cast<std::uint64_t>(usage_page) << 32) | usage;
}

std::string HexValue(std::uint32_t value) {
  std::ostringstream stream;
  stream << "0x" << std::hex << std::uppercase << value;
  return stream.str();
}

std::string FormatIoReturn(IOReturn value) {
  std::ostringstream stream;
  stream << HexValue(static_cast<std::uint32_t>(value));
  const char* message = mach_error_string(value);
  if (message != nullptr && *message != '\0') {
    stream << " (" << message << ')';
  }
  return stream.str();
}

std::string DescribeUsage(std::uint32_t usage_page, std::uint32_t usage) {
  return "usagePage=" + HexValue(usage_page) + " usage=" + HexValue(usage);
}

std::string CopyCfString(CFTypeRef value) {
  if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
    return "";
  }

  char buffer[kDeviceNameBufferSize];
  if (!CFStringGetCString(static_cast<CFStringRef>(value),
                          buffer,
                          sizeof(buffer),
                          kCFStringEncodingUTF8)) {
    return "";
  }
  return buffer;
}

std::string DeviceName(IOHIDDeviceRef device) {
  if (device == nullptr) {
    return "unknown device";
  }

  const std::string product = CopyCfString(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey)));
  if (!product.empty()) {
    return product;
  }

  const std::string manufacturer =
      CopyCfString(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDManufacturerKey)));
  if (!manufacturer.empty()) {
    return manufacturer;
  }

  return "unknown device";
}

CFMutableDictionaryRef CreateDeviceMatch(std::uint32_t usage_page, std::uint32_t usage) {
  CFMutableDictionaryRef match = CFDictionaryCreateMutable(
      kCFAllocatorDefault,
      0,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  if (match == nullptr) {
    return nullptr;
  }

  const int page_value = static_cast<int>(usage_page);
  const int usage_value = static_cast<int>(usage);
  CFNumberRef page = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &page_value);
  CFNumberRef use = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &usage_value);
  if (page != nullptr) {
    CFDictionarySetValue(match, CFSTR(kIOHIDDeviceUsagePageKey), page);
    CFRelease(page);
  }
  if (use != nullptr) {
    CFDictionarySetValue(match, CFSTR(kIOHIDDeviceUsageKey), use);
    CFRelease(use);
  }

  return match;
}

std::string NormalizeUsage(std::uint32_t usage_page, std::uint32_t usage) {
  if (usage_page != kHIDPage_KeyboardOrKeypad) {
    return "";
  }

  switch (usage) {
    case kHIDUsage_KeyboardGraveAccentAndTilde:
      return "KEY_BACKTICK";
    case kHIDUsage_KeyboardEqualSign:
      return "KEY_EQUALS";
    default:
      return "";
  }
}

class MacosHidInputListener final : public NativeInputListener {
 public:
  MacosHidInputListener(NativeInputEventCallback event_callback, NativeInputLogCallback log_callback)
      : event_callback_(std::move(event_callback)), log_callback_(std::move(log_callback)) {}

  ~MacosHidInputListener() override { stop(); }

  bool start(std::string& error_detail) override {
    if (started_) {
      return true;
    }

    manager_ = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (manager_ == nullptr) {
      error_detail = "failed to create IOHIDManager";
      return false;
    }

    CFMutableDictionaryRef keyboard_match =
        CreateDeviceMatch(kHIDPage_GenericDesktop, kHIDUsage_GD_Keyboard);
    if (keyboard_match == nullptr) {
      error_detail = "failed to create HID keyboard match dictionary";
      return false;
    }

    const void* values[] = {keyboard_match};
    CFArrayRef matches = CFArrayCreate(kCFAllocatorDefault, values, 1, &kCFTypeArrayCallBacks);
    CFRelease(keyboard_match);
    if (matches == nullptr) {
      error_detail = "failed to create HID match array";
      return false;
    }

    IOHIDManagerSetDeviceMatchingMultiple(manager_, matches);
    CFRelease(matches);

    IOHIDManagerRegisterDeviceMatchingCallback(manager_, &HandleDeviceMatched, this);
    IOHIDManagerRegisterDeviceRemovalCallback(manager_, &HandleDeviceRemoved, this);
    IOHIDManagerRegisterInputValueCallback(manager_, &HandleInputValue, this);

    run_loop_ = CFRunLoopGetCurrent();
    IOHIDManagerScheduleWithRunLoop(manager_, run_loop_, kCFRunLoopDefaultMode);

    const IOReturn open_result = IOHIDManagerOpen(manager_, kIOHIDOptionsTypeNone);
    if (open_result != kIOReturnSuccess) {
      error_detail = "failed to open IOHIDManager: " + FormatIoReturn(open_result);
      stop();
      return false;
    }

    started_ = true;
    Log("camera-bridge: macOS HID input enabled for keyboard events (backtick => KEY_BACKTICK, equals => KEY_EQUALS)");
    return true;
  }

  void stop() override {
    pressed_usages_.clear();
    logged_unsupported_usages_.clear();

    if (manager_ != nullptr) {
      IOHIDManagerUnscheduleFromRunLoop(manager_, run_loop_, kCFRunLoopDefaultMode);
      IOHIDManagerClose(manager_, kIOHIDOptionsTypeNone);
      CFRelease(manager_);
      manager_ = nullptr;
    }

    run_loop_ = nullptr;
    started_ = false;
  }

 private:
  static void HandleDeviceMatched(void* context,
                                  IOReturn,
                                  void*,
                                  IOHIDDeviceRef device) {
    if (context == nullptr) {
      return;
    }
    static_cast<MacosHidInputListener*>(context)->onDeviceMatched(device);
  }

  static void HandleDeviceRemoved(void* context,
                                  IOReturn,
                                  void*,
                                  IOHIDDeviceRef device) {
    if (context == nullptr) {
      return;
    }
    static_cast<MacosHidInputListener*>(context)->onDeviceRemoved(device);
  }

  static void HandleInputValue(void* context,
                               IOReturn,
                               void*,
                               IOHIDValueRef value) {
    if (context == nullptr) {
      return;
    }
    static_cast<MacosHidInputListener*>(context)->onInputValue(value);
  }

  void onDeviceMatched(IOHIDDeviceRef device) {
    Log("camera-bridge: macOS HID keyboard detected: " + DeviceName(device));
  }

  void onDeviceRemoved(IOHIDDeviceRef device) {
    Log("camera-bridge: macOS HID keyboard removed: " + DeviceName(device));
  }

  void onInputValue(IOHIDValueRef value) {
    if (value == nullptr) {
      return;
    }

    IOHIDElementRef element = IOHIDValueGetElement(value);
    if (element == nullptr) {
      return;
    }

    const std::uint32_t usage_page = IOHIDElementGetUsagePage(element);
    const std::uint32_t usage = IOHIDElementGetUsage(element);
    const std::int64_t int_value = IOHIDValueGetIntegerValue(value);
    const std::uint64_t usage_key = UsageKey(usage_page, usage);

    if (int_value == 0) {
      pressed_usages_.erase(usage_key);
      return;
    }

    if (!pressed_usages_.insert(usage_key).second) {
      return;
    }

    const std::string input_id = NormalizeUsage(usage_page, usage);
    if (input_id.empty()) {
      logUnsupportedUsage(usage_page, usage);
      return;
    }

    if (event_callback_) {
      NativeInputEvent event;
      event.source_name = "macOS HID input";
      event.input_id = input_id;
      event.detail = DescribeUsage(usage_page, usage);
      event_callback_(std::move(event));
    }

    Log("camera-bridge: macOS HID " + DescribeUsage(usage_page, usage) + " -> " + input_id);
  }

  void logUnsupportedUsage(std::uint32_t usage_page, std::uint32_t usage) {
    const std::uint64_t usage_key = UsageKey(usage_page, usage);
    if (!logged_unsupported_usages_.insert(usage_key).second) {
      return;
    }

    Log("camera-bridge: macOS HID ignoring unsupported key " + DescribeUsage(usage_page, usage));
  }

  void Log(const std::string& line) const {
    if (log_callback_) {
      log_callback_(line);
    }
  }

  IOHIDManagerRef manager_ = nullptr;
  CFRunLoopRef run_loop_ = nullptr;
  bool started_ = false;
  std::unordered_set<std::uint64_t> pressed_usages_;
  std::unordered_set<std::uint64_t> logged_unsupported_usages_;
  NativeInputEventCallback event_callback_;
  NativeInputLogCallback log_callback_;
};

}  // namespace

std::unique_ptr<NativeInputListener> CreateMacosHidInputListener(
    NativeInputEventCallback event_callback,
    NativeInputLogCallback log_callback) {
  return std::make_unique<MacosHidInputListener>(std::move(event_callback), std::move(log_callback));
}
