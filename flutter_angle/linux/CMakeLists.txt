# The Flutter tooling requires that developers have CMake 3.10 or later
# installed. You should not increase this version, as doing so will cause
# the plugin to fail to compile for some customers of the plugin.
cmake_minimum_required(VERSION 3.10)

# Project-level configuration.
set(PROJECT_NAME "flutter_angle")
project(${PROJECT_NAME} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# This value is used when generating builds using this plugin, so it must
# not be changed.
set(PLUGIN_NAME "flutter_angle_plugin")

find_package(PkgConfig REQUIRED)
pkg_check_modules(FLUTTER_ANGLE_EGL REQUIRED IMPORTED_TARGET egl glesv2)

add_library(${PLUGIN_NAME} SHARED
  "flutter_angle_plugin.cc"
  "fl_angle_texture_gl.cc"
)

# Symbols are hidden by default to reduce the chance of accidental conflicts
# between plugins. Only symbols marked with FLUTTER_PLUGIN_EXPORT are visible.
set_target_properties(${PLUGIN_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_definitions(${PLUGIN_NAME} PRIVATE FLUTTER_PLUGIN_IMPL)
target_compile_options(${PLUGIN_NAME} PRIVATE -Wall -Wno-error)

target_include_directories(${PLUGIN_NAME} INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(${PLUGIN_NAME} PRIVATE flutter)
target_link_libraries(${PLUGIN_NAME} PRIVATE PkgConfig::GTK)
# libEGL and libGLESv2 are linked on purpose: the Dart side of flutter_angle
# resolves egl* and gl* symbols via DynamicLibrary.process(), so they must be
# loaded into the process (globally) by this plugin.
target_link_libraries(${PLUGIN_NAME} PRIVATE PkgConfig::FLUTTER_ANGLE_EGL)

# List of absolute paths to libraries that should be bundled with the plugin.
set(flutter_angle_bundled_libraries
  ""
  PARENT_SCOPE
)
