cmake_minimum_required(VERSION 3.20)

project(photobooth_tether LANGUAGES CXX)

option(PHOTBOOTH_ENABLE_CAMERA_BRIDGE "Build the native Canon camera bridge" ON)

if(PHOTBOOTH_ENABLE_CAMERA_BRIDGE)
  add_subdirectory(camera-bridge)
endif()
