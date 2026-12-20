# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)
project(TeensyFX VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TEENSYFX_BUILD_PLUGIN "Build the VPX plugin" ON)
option(TEENSYFX_BUILD_CLI "Build the teensyfx-cli tool" ON)

set(VPX_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vpx-plugin-sdk" CACHE PATH "Folder holding the VPX plugin SDK headers (plugins/*.h)")

if(MSVC)
   # Static runtime: the plugin dll has no dependency on the VC++ redistributable
   set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
   add_compile_options(/utf-8 /Zc:__cplusplus /EHsc /W3 /permissive-)
   add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
   add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# Core library: everything that does not depend on VPX (testable from the CLI)
add_library(teensyfx_core STATIC
   src/core/Color.cpp
   src/core/Json.cpp
   src/core/Log.cpp
   src/core/Events.cpp
   src/core/Palette.cpp
   src/core/Layout.cpp
   src/core/ZoneMapper.cpp
   src/core/TeensyDriver.cpp
   src/core/Effects.cpp
   src/core/LedFx.cpp
   src/core/Compositor.cpp
   src/core/Engine.cpp
   src/core/DofConfig.cpp
   src/core/DofEngine.cpp
   src/core/DofLoader.cpp
   src/core/DofConvert.cpp
   src/core/PixelFont.cpp
   src/core/Fallback.cpp
   src/core/VpxTable.cpp
   src/core/TableMap.cpp
   src/core/AutoPalette.cpp
   src/core/PackUpdater.cpp
   src/core/Dmd.cpp
)
if(WIN32)
   target_sources(teensyfx_core PRIVATE src/platform/SerialPortWin32.cpp)
   target_link_libraries(teensyfx_core PUBLIC setupapi advapi32)
else()
   target_sources(teensyfx_core PRIVATE src/platform/SerialPortPosix.cpp)
   find_package(Threads REQUIRED)
   target_link_libraries(teensyfx_core PUBLIC Threads::Threads)
endif()
target_include_directories(teensyfx_core PUBLIC include PRIVATE third_party/stb)

# ---------------------------------------------------------------------------
# VPX plugin
if(TEENSYFX_BUILD_PLUGIN)
   add_library(teensyfx_plugin MODULE
      src/plugin/TeensyFXPlugin.cpp
      ${VPX_SDK_DIR}/plugins/B2SPluginEventStream.cpp
   )
   target_include_directories(teensyfx_plugin PRIVATE ${VPX_SDK_DIR})
   target_link_libraries(teensyfx_plugin PRIVATE teensyfx_core)
   if(WIN32)
      if(CMAKE_SIZEOF_VOID_P EQUAL 8)
         set(TEENSYFX_PLUGIN_NAME "plugin-teensyfx64")
      else()
         set(TEENSYFX_PLUGIN_NAME "plugin-teensyfx")
      endif()
   else()
      set(TEENSYFX_PLUGIN_NAME "plugin-teensyfx")
   endif()
   set_target_properties(teensyfx_plugin PROPERTIES PREFIX "" OUTPUT_NAME "${TEENSYFX_PLUGIN_NAME}")
   if(NOT WIN32)
      set_target_properties(teensyfx_plugin PROPERTIES CXX_VISIBILITY_PRESET hidden)
   endif()
endif()

# ---------------------------------------------------------------------------
# Command line tool: probe/test hardware, import DOF cabinets, validate and preview packs
if(TEENSYFX_BUILD_CLI)
   add_executable(teensyfx-cli src/tools/teensyfx_cli.cpp)
   target_link_libraries(teensyfx-cli PRIVATE teensyfx_core)
   target_include_directories(teensyfx-cli PRIVATE third_party/stb)
endif()
