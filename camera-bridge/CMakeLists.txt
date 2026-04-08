cmake_minimum_required(VERSION 3.20)

project(camera_bridge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(CAMERA_BRIDGE_ENABLE_APP_SANDBOX "Enable macOS app sandbox entitlements for the app host" OFF)

if(APPLE)
  enable_language(OBJCXX)
endif()

set(EDSDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vendor/edsdk" CACHE PATH "Canon EDSDK root directory")
set(EDSDK_INCLUDE_DIR "${EDSDK_ROOT}/include" CACHE PATH "Canon EDSDK include directory")

if(APPLE)
  set(_default_edsdk_lib "${EDSDK_ROOT}/lib/macos/EDSDK.framework/EDSDK")
elseif(WIN32)
  set(_default_edsdk_lib "${EDSDK_ROOT}/lib/windows/EDSDK.lib")
else()
  message(FATAL_ERROR "camera-bridge currently supports only macOS and Windows EDSDK builds.")
endif()

set(EDSDK_LIB "${_default_edsdk_lib}" CACHE FILEPATH "Canon EDSDK native library path")

if(NOT EXISTS "${EDSDK_INCLUDE_DIR}/EDSDK.h")
  message(FATAL_ERROR "Canon EDSDK headers not found. Set EDSDK_INCLUDE_DIR or install the SDK under ${EDSDK_ROOT}.")
endif()

if(NOT EDSDK_LIB OR NOT EXISTS "${EDSDK_LIB}")
  message(FATAL_ERROR "Canon EDSDK library not found. Set EDSDK_LIB or install the SDK under ${EDSDK_ROOT}.")
endif()

add_library(canon_edsdk UNKNOWN IMPORTED GLOBAL)
set_target_properties(canon_edsdk PROPERTIES
  IMPORTED_LOCATION "${EDSDK_LIB}"
)

add_executable(camera_bridge_cli
  src/main.cpp
  src/camera_api_server.cpp
  src/edsdk_bridge.cpp
  src/native_input.cpp
  src/normalized_actions.cpp
)

set_target_properties(camera_bridge_cli PROPERTIES
  OUTPUT_NAME "camera-bridge"
)

target_include_directories(camera_bridge_cli
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${EDSDK_INCLUDE_DIR}"
)

if(APPLE)
  target_compile_definitions(camera_bridge_cli PRIVATE __MACOS__)
  target_link_libraries(camera_bridge_cli PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()

target_link_libraries(camera_bridge_cli PRIVATE canon_edsdk)
if(WIN32)
  target_link_libraries(camera_bridge_cli PRIVATE ws2_32)
endif()

if(APPLE)
  add_executable(camera_bridge_app MACOSX_BUNDLE
    src/main_macos.mm
    src/camera_api_server.cpp
    src/edsdk_bridge.cpp
    src/native_input.cpp
    src/native_input_macos.mm
    src/normalized_actions.cpp
  )

  set_target_properties(camera_bridge_app PROPERTIES
    OUTPUT_NAME "camera-bridge-app"
    MACOSX_BUNDLE_BUNDLE_NAME "Camera Bridge"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.dasbooth.camera-bridge"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist"
  )

  if(CMAKE_GENERATOR STREQUAL "Xcode")
    set_target_properties(camera_bridge_app PROPERTIES
      XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
      XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "AG27C66U9G"
      XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Apple Development"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "io.dasbooth.camera-bridge"
      XCODE_ATTRIBUTE_ENABLE_HARDENED_RUNTIME "NO"
    )

    if(CAMERA_BRIDGE_ENABLE_APP_SANDBOX)
      set_target_properties(camera_bridge_app PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_CURRENT_SOURCE_DIR}/macos/CameraBridge.entitlements"
        XCODE_ATTRIBUTE_ENABLE_APP_SANDBOX "YES"
      )
    else()
      set_target_properties(camera_bridge_app PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS ""
        XCODE_ATTRIBUTE_ENABLE_APP_SANDBOX "NO"
      )
    endif()
  endif()

  target_include_directories(camera_bridge_app
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${EDSDK_INCLUDE_DIR}"
  )

  target_compile_definitions(camera_bridge_app PRIVATE __MACOS__)
  target_link_libraries(camera_bridge_app PRIVATE canon_edsdk "-framework AppKit" "-framework CoreFoundation" "-framework IOKit")

  add_custom_command(TARGET camera_bridge_app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy
      "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist"
      "$<TARGET_BUNDLE_CONTENT_DIR:camera_bridge_app>/Info.plist"
    COMMENT "Copying explicit Info.plist into camera-bridge-app bundle"
    VERBATIM
  )

  if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
    find_program(CODESIGN_EXECUTABLE codesign REQUIRED)
    if(CAMERA_BRIDGE_ENABLE_APP_SANDBOX)
      add_custom_command(TARGET camera_bridge_app POST_BUILD
        COMMAND "${CODESIGN_EXECUTABLE}"
          --force
          --deep
          --sign -
          --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/macos/CameraBridge.entitlements"
          "$<TARGET_BUNDLE_DIR:camera_bridge_app>"
        COMMENT "Ad-hoc signing camera-bridge-app with sandbox entitlements"
        VERBATIM
      )
    else()
      add_custom_command(TARGET camera_bridge_app POST_BUILD
        COMMAND "${CODESIGN_EXECUTABLE}"
          --force
          --deep
          --sign -
          "$<TARGET_BUNDLE_DIR:camera_bridge_app>"
        COMMENT "Ad-hoc signing camera-bridge-app without sandbox entitlements"
        VERBATIM
      )
    endif()
  endif()
endif()

if(APPLE)
  target_sources(camera_bridge_cli PRIVATE src/native_input_macos.mm)
endif()
