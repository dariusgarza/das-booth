cmake_minimum_required(VERSION 3.20)

project(camera_bridge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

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
  src/edsdk_bridge.cpp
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
  target_link_libraries(camera_bridge_cli PRIVATE "-framework CoreFoundation")
endif()

target_link_libraries(camera_bridge_cli PRIVATE canon_edsdk)
