cmake_minimum_required(VERSION 3.24)
project(RiffMaster VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Shared prebuilt dependencies (outside the repo, reused by every worktree).
# Override with -DRIFFMASTER_DEPS=... or the RIFFMASTER_DEPS environment var.
# ---------------------------------------------------------------------------
if(NOT RIFFMASTER_DEPS)
  if(DEFINED ENV{RIFFMASTER_DEPS})
    set(RIFFMASTER_DEPS "$ENV{RIFFMASTER_DEPS}")
  elseif(WIN32)
    set(RIFFMASTER_DEPS "C:/dev/deps/riffmaster")
  else()
    set(RIFFMASTER_DEPS "$ENV{HOME}/.local/share/riffmaster-deps")
  endif()
endif()
file(TO_CMAKE_PATH "${RIFFMASTER_DEPS}" RIFFMASTER_DEPS)
set(RIFFMASTER_DEPS "${RIFFMASTER_DEPS}" CACHE PATH "Shared RiffMaster dependency root")
message(STATUS "RiffMaster deps: ${RIFFMASTER_DEPS}")

include(cmake/Dependencies.cmake)

# ---------------------------------------------------------------------------
# Sources, grouped by module. Each module is owned by one piece; see
# ARCHITECTURE.md. Modules add their own .cpp files to their own list file.
# ---------------------------------------------------------------------------
set(RM_SOURCES)
include(src/audio/sources.cmake)
include(src/app/sources.cmake)
include(src/ui/sources.cmake)
include(src/waveform/sources.cmake)
include(src/loop/sources.cmake)
include(src/stretch/sources.cmake)
include(src/stems/sources.cmake)

if(WIN32)
  list(APPEND RM_SOURCES resources/riffmaster.rc)
endif()

add_executable(riffmaster WIN32 MACOSX_BUNDLE ${RM_SOURCES})
target_include_directories(riffmaster PRIVATE src)
target_link_libraries(riffmaster PRIVATE wx::core wx::net wx::base rm::miniaudio rm::rubberband rm::onnxruntime)
target_compile_definitions(riffmaster PRIVATE
  RIFFMASTER_VERSION="${PROJECT_VERSION}"
  RIFFMASTER_DEPS_DIR="${RIFFMASTER_DEPS}"
  RIFFMASTER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

if(MSVC)
  target_compile_options(riffmaster PRIVATE /W4 /permissive- /utf-8 /MP
    /wd4100 /wd4996)
  target_compile_definitions(riffmaster PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN)
  # wx.rc embeds the (per-monitor DPI aware) manifest; don't let the linker add another.
  target_link_options(riffmaster PRIVATE /MANIFEST:NO)
  set_property(TARGET riffmaster PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
else()
  target_compile_options(riffmaster PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Native stem separation runtime: ONNX Runtime (+ DirectML on Windows) next to the executable, and the
# separation model graphs (no weights; those are downloaded on first use, see src/stems/MODELS.md).
if(ONNXRUNTIME_RUNTIME_FILES)
  add_custom_command(TARGET riffmaster POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ONNXRUNTIME_RUNTIME_FILES} "$<TARGET_FILE_DIR:riffmaster>")
endif()
add_custom_command(TARGET riffmaster POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/models" "$<TARGET_FILE_DIR:riffmaster>/models")
