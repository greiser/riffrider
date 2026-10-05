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
include(src/countin/sources.cmake)
include(src/rt/sources.cmake)
include(src/edit/sources.cmake)
include(src/isolate/sources.cmake)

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

# ---------------------------------------------------------------------------
# Install / package: `cmake --install build --prefix <dir>` or `cpack` (ZIP) in
# the build dir gives a self-contained app folder: the exe, the ONNX Runtime
# (+ DirectML) DLLs, the separation graphs in models/, the MSVC runtime and the
# third-party licenses. No Python anywhere: stem separation is in-process.
# ---------------------------------------------------------------------------
if(APPLE)
  set(RM_INSTALL_BIN ".")
  set(RM_INSTALL_RUNTIME "riffmaster.app/Contents/MacOS")   # next to the executable inside the bundle
else()
  set(RM_INSTALL_BIN ".")
  set(RM_INSTALL_RUNTIME ".")
endif()
install(TARGETS riffmaster RUNTIME DESTINATION "${RM_INSTALL_BIN}" BUNDLE DESTINATION "${RM_INSTALL_BIN}")
if(ONNXRUNTIME_RUNTIME_FILES)
  install(FILES ${ONNXRUNTIME_RUNTIME_FILES} DESTINATION "${RM_INSTALL_RUNTIME}")
  foreach(lic LICENSE ThirdPartyNotices.txt DirectML-LICENSE.txt)
    if(EXISTS "${RIFFMASTER_DEPS}/onnxruntime/${lic}")
      install(FILES "${RIFFMASTER_DEPS}/onnxruntime/${lic}" DESTINATION "licenses/onnxruntime")
    endif()
  endforeach()
endif()
if(NOT WIN32 AND NOT APPLE)
  set_target_properties(riffmaster PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
if(RM_INSTALL_RUNTIME STREQUAL ".")
  set(RM_INSTALL_MODELS "models")
else()
  set(RM_INSTALL_MODELS "${RM_INSTALL_RUNTIME}/models")
endif()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/models/" DESTINATION "${RM_INSTALL_MODELS}"
        PATTERN ".gitattributes" EXCLUDE)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/MODELS.md" DESTINATION "licenses")
if(MSVC)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${RM_INSTALL_RUNTIME}")
  set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
  include(InstallRequiredSystemLibraries)
endif()
set(CPACK_PACKAGE_NAME "RiffMaster")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_FILE_NAME "RiffMaster-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}")
include(CPack)

# Checks (ctest --test-dir build): American English in every user-visible text (tools/check-american.ps1).
enable_testing()
find_program(RM_PWSH NAMES pwsh powershell)
if(RM_PWSH)
  add_test(NAME american-english
           COMMAND "${RM_PWSH}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-american.ps1")
endif()
