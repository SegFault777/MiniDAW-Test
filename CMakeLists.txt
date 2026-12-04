# MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
# Copyright (C) 2026 MiniDAW contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build for Linux and macOS (Windows is built by build.sh with MSVC).
#
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#   ctest --test-dir build          (with -DMINIDAW_BUILD_TESTS=ON)
#
# Targets:
#   MiniDAWQt       the Qt version (needs Qt 6.4 or newer: Core, Gui, Widgets)          Linux, macOS
#   MiniDAWVulkan   the Vulkan version (X11 + Vulkan loader, no Qt)                      Linux
# Packages: see packaging/ and the CPack section at the end.
cmake_minimum_required(VERSION 3.21)
project(MiniDAW VERSION 0.13.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(MINIDAW_VERSION "0.13" CACHE STRING "Version shown in the program")
option(MINIDAW_BUILD_QT "Build the Qt version" ON)
option(MINIDAW_BUILD_VULKAN "Build the Vulkan version (Linux)" ON)
option(MINIDAW_BUILD_TESTS "Build the tests" OFF)
option(MINIDAW_NATIVE_ARCH "Tune for this machine (-march=native): faster, but the binary only runs on similar CPUs" OFF)

find_package(Threads REQUIRED)

# ------------------------------------------------------------------------------------------------ the engine (no Qt, no GUI)
file(GLOB ENGINE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/dsp/*.cpp src/platform/*.cpp)
add_library(minidaw_engine STATIC ${ENGINE_SOURCES})
target_include_directories(minidaw_engine PUBLIC src)
target_compile_definitions(minidaw_engine PUBLIC MINIDAW_VERSION="${MINIDAW_VERSION}")
target_link_libraries(minidaw_engine PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(minidaw_engine PRIVATE -Wall -Wextra -Wno-unused-parameter)
  # The audio code does not need strict IEEE behaviour (no errno from math functions, no signalling NaNs): this lets the compiler
  # vectorize the DSP loops. Denormals are flushed in the audio thread (see the engine), not here.
  target_compile_options(minidaw_engine PRIVATE -fno-math-errno -fno-trapping-math)
  if(MINIDAW_NATIVE_ARCH)
    target_compile_options(minidaw_engine PUBLIC -march=native)
  endif()
endif()
if(APPLE)
  target_link_libraries(minidaw_engine PUBLIC "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreMIDI" "-framework CoreFoundation")
endif()

# ------------------------------------------------------------------------------------------------ the Qt version
if(MINIDAW_BUILD_QT)
  find_package(Qt6 6.4 QUIET COMPONENTS Core Gui Widgets)
  if(Qt6_FOUND)
    set(CMAKE_AUTOMOC ON)
    file(GLOB QT_SOURCES CONFIGURE_DEPENDS src/*.cpp)
    if(APPLE)
      add_executable(MiniDAWQt MACOSX_BUNDLE ${QT_SOURCES})
      set_target_properties(MiniDAWQt PROPERTIES OUTPUT_NAME "MiniDAW" MACOSX_BUNDLE_BUNDLE_NAME "MiniDAW"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.minidaw.MiniDAW" MACOSX_BUNDLE_SHORT_VERSION_STRING "${MINIDAW_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}" MACOSX_BUNDLE_ICON_FILE "MiniDAW.icns")
    else()
      add_executable(MiniDAWQt ${QT_SOURCES})
      set_target_properties(MiniDAWQt PROPERTIES OUTPUT_NAME "minidaw-qt")
    endif()
    target_link_libraries(MiniDAWQt PRIVATE minidaw_engine Qt6::Core Qt6::Gui Qt6::Widgets)
    target_compile_definitions(MiniDAWQt PRIVATE QT_NO_DEBUG)
  else()
    message(STATUS "Qt 6 not found: the Qt version is not built")
  endif()
endif()

# ------------------------------------------------------------------------------------------------ the Vulkan version (Linux)
if(MINIDAW_BUILD_VULKAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${CMAKE_SOURCE_DIR}/src/vulkan/VkMainLinux.cpp")
  find_package(Vulkan QUIET)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(XCB QUIET IMPORTED_TARGET xcb xcb-xkb xkbcommon xkbcommon-x11)
  endif()
  find_program(GLSLANG_VALIDATOR NAMES glslangValidator glslc)
  if(Vulkan_FOUND AND XCB_FOUND AND GLSLANG_VALIDATOR)
    file(GLOB VK_SOURCES CONFIGURE_DEPENDS src/vulkan/*.cpp)
    list(REMOVE_ITEM VK_SOURCES "${CMAKE_SOURCE_DIR}/src/vulkan/VkMain.cpp")   # the Win32 shell
    list(APPEND VK_SOURCES src/ui/FontData.cpp)
    add_executable(MiniDAWVulkan ${VK_SOURCES})
    set_target_properties(MiniDAWVulkan PROPERTIES OUTPUT_NAME "minidaw-vulkan")
    target_link_libraries(MiniDAWVulkan PRIVATE minidaw_engine PkgConfig::XCB)
    target_link_options(MiniDAWVulkan PRIVATE -rdynamic)   # function names in the crash report (backtrace_symbols); they survive strip --strip-unneeded
    target_include_directories(MiniDAWVulkan PRIVATE ${Vulkan_INCLUDE_DIRS})
    # the shaders, compiled to SPIR-V next to the program (the program looks in ./shaders)
    set(SHADER_DIR "${CMAKE_BINARY_DIR}/shaders")
    set(SPV_FILES "")
    foreach(stage vert frag)
      set(src "${CMAKE_SOURCE_DIR}/src/vulkan/shaders/ui.${stage}")
      set(out "${SHADER_DIR}/ui.${stage}.spv")
      if(GLSLANG_VALIDATOR MATCHES "glslc")
        add_custom_command(OUTPUT ${out} COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_DIR} COMMAND ${GLSLANG_VALIDATOR} ${src} -o ${out} DEPENDS ${src})
      else()
        add_custom_command(OUTPUT ${out} COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_DIR} COMMAND ${GLSLANG_VALIDATOR} -V ${src} -o ${out} DEPENDS ${src})
      endif()
      list(APPEND SPV_FILES ${out})
    endforeach()
    add_custom_target(MiniDAWShaders ALL DEPENDS ${SPV_FILES})
    add_dependencies(MiniDAWVulkan MiniDAWShaders)
  else()
    message(STATUS "Vulkan headers, xcb / xkbcommon-x11 or glslangValidator not found: the Vulkan version is not built")
  endif()
endif()

# ------------------------------------------------------------------------------------------------ tests
if(MINIDAW_BUILD_TESTS)
  enable_testing()
  function(minidaw_test name)
    add_executable(${name} tests/${name}.cpp ${ARGN})
    target_link_libraries(${name} PRIVATE minidaw_engine)
    add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests)
  endfunction()
  minidaw_test(core_tests)
  # the two example plug-ins that platform_tests scans (tests/run.sh builds them the same way into /tmp/mdplugins)
  set(MD_PLUGIN_DIR "${CMAKE_BINARY_DIR}/mdplugins")
  foreach(plugin tremolo bitcrusher)
    add_library(md_${plugin} MODULE plugin-sdk/examples/${plugin}.cpp)
    set_target_properties(md_${plugin} PROPERTIES PREFIX "" SUFFIX ".so" LIBRARY_OUTPUT_DIRECTORY "${MD_PLUGIN_DIR}")
    target_compile_features(md_${plugin} PRIVATE cxx_std_17)
  endforeach()
  minidaw_test(platform_tests)
  add_dependencies(platform_tests md_tremolo md_bitcrusher)
  set_tests_properties(platform_tests PROPERTIES ENVIRONMENT "MINIDAW_TEST_PLUGINS=${MD_PLUGIN_DIR}")
  minidaw_test(bridge_tests src/apple/MiniDAWBridge.cpp)
  minidaw_test(dsp_timing_tests)
  minidaw_test(dsp_music_tests)
  minidaw_test(dsp_audioops_tests)
  minidaw_test(dsp_effects_tests)
  minidaw_test(dsp_effects_extra_tests)
  file(GLOB UI_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp)
  minidaw_test(ui_tests ${UI_SOURCES})
  file(GLOB VK_TEST_SOURCES CONFIGURE_DEPENDS src/vulkan/*.cpp)
  list(FILTER VK_TEST_SOURCES EXCLUDE REGEX "Vk(Main|MainLinux|Renderer)\\.cpp$")
  minidaw_test(vulkan_tests ${VK_TEST_SOURCES} src/ui/FontData.cpp)
endif()
