cmake_minimum_required(VERSION 3.15)

# Project-level configuration.
set(PROJECT_NAME "flutter_angle")
project(${PROJECT_NAME} LANGUAGES CXX)

# This value is used when generating builds using this plugin, so it must
# not be changed
set(PLUGIN_NAME "flutter_angle_plugin")

add_library(
  ${PLUGIN_NAME} SHARED 
  "flutter_angle_plugin.cpp"
  "flutter_gl_texture.cpp"
  "opengl_exception.cpp"
)

# Apply a standard set of build settings that are configured in the
# application-level CMakeLists.txt. This can be removed for plugins that want
# full control over build settings.
apply_standard_settings(${PLUGIN_NAME})

# Symbols are hidden by default to reduce the chance of accidental conflicts
# between plugins. This should not be removed; any symbols that should be
# exported should be explicitly exported with the FLUTTER_PLUGIN_EXPORT macro.
set_target_properties(${PLUGIN_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_definitions(${PLUGIN_NAME} PRIVATE FLUTTER_PLUGIN_IMPL)
target_include_directories(${PLUGIN_NAME} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")

# Detect target architecture (supports both Visual Studio generator platform and system processor)
if(CMAKE_GENERATOR_PLATFORM MATCHES "ARM64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
  set(ANGLE_ARCH "arm64")
else()
  set(ANGLE_ARCH "x64")
endif()

target_link_directories(
  ${PLUGIN_NAME} PUBLIC 
  ${OPENGL_LIB_DIR} 
)

target_link_libraries(
  ${PLUGIN_NAME} PRIVATE 
  flutter 
  flutter_wrapper_plugin 
  "${CMAKE_CURRENT_SOURCE_DIR}/${ANGLE_ARCH}/lib/libEGL.dll.lib" 
  "${CMAKE_CURRENT_SOURCE_DIR}/${ANGLE_ARCH}/lib/libGLESv2.dll.lib"
)

# Automatically bundle all DLLs inside the architecture-specific bin folder
file(GLOB ANGLE_BUNDLED_DLLS "${CMAKE_CURRENT_SOURCE_DIR}/${ANGLE_ARCH}/bin/*.dll")

set(flutter_angle_bundled_libraries
  ${ANGLE_BUNDLED_DLLS}
  PARENT_SCOPE
)