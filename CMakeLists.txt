cmake_minimum_required(VERSION 3.24)
project(RiffRider VERSION 1.0.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Shared prebuilt dependencies (outside the repo, reused by every worktree).
# Override with -DRIFFRIDER_DEPS=... or the RIFFRIDER_DEPS environment var (the
# pre-rename spellings of both are still accepted as fallbacks).
# ---------------------------------------------------------------------------
if(NOT RIFFRIDER_DEPS AND RIFFMASTER_DEPS)   # names-check: legacy (pre-rename -D)
  set(RIFFRIDER_DEPS "${RIFFMASTER_DEPS}")   # names-check: legacy
endif()
if(NOT RIFFRIDER_DEPS)
  if(DEFINED ENV{RIFFRIDER_DEPS})
    set(RIFFRIDER_DEPS "$ENV{RIFFRIDER_DEPS}")
  elseif(DEFINED ENV{RIFFMASTER_DEPS})       # names-check: legacy (pre-rename environment)
    set(RIFFRIDER_DEPS "$ENV{RIFFMASTER_DEPS}")   # names-check: legacy
  elseif(WIN32)
    set(RIFFRIDER_DEPS "C:/dev/deps/riffrider")
  else()
    set(RIFFRIDER_DEPS "$ENV{HOME}/.local/share/riffrider-deps")
  endif()
endif()
file(TO_CMAKE_PATH "${RIFFRIDER_DEPS}" RIFFRIDER_DEPS)
set(RIFFRIDER_DEPS "${RIFFRIDER_DEPS}" CACHE PATH "Shared RiffRider dependency root")
message(STATUS "RiffRider deps: ${RIFFRIDER_DEPS}")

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
include(src/library/sources.cmake)

if(WIN32)
  list(APPEND RM_SOURCES resources/riffrider.rc)
  # the .rc's ICON line is not a tracked #include: rebuild the resources when the icon changes
  set_source_files_properties(resources/riffrider.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/riffrider.ico")
endif()

add_executable(riffrider WIN32 MACOSX_BUNDLE ${RM_SOURCES})
target_include_directories(riffrider PRIVATE src)
set_target_properties(riffrider PROPERTIES MACOSX_BUNDLE_BUNDLE_NAME "RiffRider"
  MACOSX_BUNDLE_GUI_IDENTIFIER "app.riffrider" MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_link_libraries(riffrider PRIVATE wx::core wx::net wx::base rm::miniaudio rm::rubberband rm::onnxruntime)
target_compile_definitions(riffrider PRIVATE
  RIFFRIDER_VERSION="${PROJECT_VERSION}"
  RIFFRIDER_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  RIFFRIDER_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  RIFFRIDER_VERSION_PATCH=${PROJECT_VERSION_PATCH})
# Developer builds only: compile this machine's deps and source folders in, as fallbacks when RIFFRIDER_DEPS is not
# set and no models folder sits next to the executable. Off by default, so a released executable holds no build
# machine path and never looks for model files in a folder outside the app.
option(RIFFRIDER_DEV_PATHS "Compile the deps and source folders in as fallbacks (never for a release)" OFF)
if(RIFFRIDER_DEV_PATHS)
  target_compile_definitions(riffrider PRIVATE
    RIFFRIDER_DEPS_DIR="${RIFFRIDER_DEPS}"
    RIFFRIDER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# Memory-safety switches.
#   RIFFRIDER_STL_HARDENING (default ON): the standard library checks every vector/string/span index and
#     front()/back() call in release builds too; a wrong index stops the app instead of touching other memory.
#   RIFFRIDER_ASAN (default OFF): AddressSanitizer, for a separate test build (never for a release):
#     cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DRIFFRIDER_ASAN=ON
option(RIFFRIDER_STL_HARDENING "Bounds-check standard containers in release builds" ON)
option(RIFFRIDER_ASAN "Build with AddressSanitizer (test builds only)" OFF)
if(RIFFRIDER_STL_HARDENING)
  if(MSVC)
    target_compile_definitions(riffrider PRIVATE _MSVC_STL_HARDENING=1)
  else()
    target_compile_definitions(riffrider PRIVATE _GLIBCXX_ASSERTIONS
      _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
  endif()
endif()
if(RIFFRIDER_ASAN)
  if(MSVC)
    # The prebuilt dependencies are not instrumented, so the container annotations (which must match across every
    # object that shares a vector or string) are off; heap, stack and global overflows and use-after-free are caught.
    target_compile_options(riffrider PRIVATE /fsanitize=address /Zi)
    target_compile_definitions(riffrider PRIVATE _DISABLE_STL_ANNOTATION)
    target_link_options(riffrider PRIVATE /INCREMENTAL:NO /DEBUG)
  else()
    target_compile_options(riffrider PRIVATE -fsanitize=address -fno-omit-frame-pointer -g)
    target_link_options(riffrider PRIVATE -fsanitize=address)
  endif()
endif()

if(MSVC)
  target_compile_options(riffrider PRIVATE /W4 /permissive- /utf-8 /MP
    /wd4100 /wd4996)
  target_compile_definitions(riffrider PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN)
  # __FILE__ (in assert texts, also those of the wxWidgets headers) holds no build-machine folder: paths under
  # the deps and source folders are stored relative to them. docs/BUILDING.md builds wxWidgets the same way.
  # (One call per option: a path that ends in a backslash right before a list separator would swallow it.)
  foreach(dir "${RIFFRIDER_DEPS}" "${CMAKE_CURRENT_SOURCE_DIR}")
    file(TO_NATIVE_PATH "${dir}" RM_TRIM_DIR)
    target_compile_options(riffrider PRIVATE "/d1trimfile:${RM_TRIM_DIR}\\")
  endforeach()
  # wx.rc embeds the (per-monitor DPI aware) manifest; don't let the linker add another.
  target_link_options(riffrider PRIVATE /MANIFEST:NO)
  # Exploit mitigations, on top of the defaults (/GS, ASLR, DEP): Control Flow Guard checks every indirect call
  # against the functions the program really has, and /CETCOMPAT lets Windows keep a hardware shadow stack of
  # return addresses on processors that have one. Both make a memory error in a file parser far harder to turn
  # into running code. Not with AddressSanitizer (its runtime is not built for either).
  if(NOT RIFFRIDER_ASAN)
    target_compile_options(riffrider PRIVATE /guard:cf)
    target_link_options(riffrider PRIVATE /guard:cf /CETCOMPAT)
  endif()
  set_property(TARGET riffrider PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  # Round 13 (startup): ONNX Runtime (17 MB, heavy static initialization) loads when stems are first separated, not
  # before the splash can show.
  if(ONNXRUNTIME_LIB)
    target_link_options(riffrider PRIVATE /DELAYLOAD:onnxruntime.dll)
    target_link_libraries(riffrider PRIVATE delayimp)
  endif()
else()
  target_compile_options(riffrider PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Native stem separation runtime: ONNX Runtime (+ DirectML on Windows) next to the executable, and the
# separation model graphs (no weights; those are downloaded on first use, see src/stems/MODELS.md).
if(ONNXRUNTIME_RUNTIME_FILES)
  add_custom_command(TARGET riffrider POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ONNXRUNTIME_RUNTIME_FILES} "$<TARGET_FILE_DIR:riffrider>")
endif()
add_custom_command(TARGET riffrider POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/models" "$<TARGET_FILE_DIR:riffrider>/models")

# ---------------------------------------------------------------------------
# Install / package: `cmake --install build --prefix <dir>` or `cpack` (ZIP) in
# the build dir gives a self-contained app folder: the exe, the ONNX Runtime
# (+ DirectML) DLLs, the separation graphs in models/, the MSVC runtime and the
# third-party licenses. No Python anywhere: stem separation is in-process.
# ---------------------------------------------------------------------------
if(APPLE)
  set(RM_INSTALL_BIN ".")
  set(RM_INSTALL_RUNTIME "riffrider.app/Contents/MacOS")   # next to the executable inside the bundle
else()
  set(RM_INSTALL_BIN ".")
  set(RM_INSTALL_RUNTIME ".")
endif()
install(TARGETS riffrider RUNTIME DESTINATION "${RM_INSTALL_BIN}" BUNDLE DESTINATION "${RM_INSTALL_BIN}")
if(ONNXRUNTIME_RUNTIME_FILES)
  install(FILES ${ONNXRUNTIME_RUNTIME_FILES} DESTINATION "${RM_INSTALL_RUNTIME}")
  foreach(lic LICENSE ThirdPartyNotices.txt DirectML-LICENSE.txt)
    if(EXISTS "${RIFFRIDER_DEPS}/onnxruntime/${lic}")
      install(FILES "${RIFFRIDER_DEPS}/onnxruntime/${lic}" DESTINATION "licenses/onnxruntime")
    endif()
  endforeach()
endif()
if(NOT WIN32 AND NOT APPLE)
  set_target_properties(riffrider PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
if(RM_INSTALL_RUNTIME STREQUAL ".")
  set(RM_INSTALL_MODELS "models")
else()
  set(RM_INSTALL_MODELS "${RM_INSTALL_RUNTIME}/models")
endif()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/models/" DESTINATION "${RM_INSTALL_MODELS}"
        PATTERN ".gitattributes" EXCLUDE)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/stems/MODELS.md" DESTINATION "licenses")

# Licenses of the libraries linked into the executable (statically or as DLLs), taken from
# the dependency source trees, plus the package's NOTICE and README.
set(RM_DEP_SRC "${RIFFRIDER_DEPS}/src")
set(RM_WX_SRC "${RM_DEP_SRC}/wxWidgets-3.3.3")
foreach(pair
    "rubberband|${RM_DEP_SRC}/rubberband-4.0.0/COPYING"
    "miniaudio|${RM_DEP_SRC}/miniaudio-0.11.25/LICENSE"
    "wxwidgets|${RM_WX_SRC}/docs/licence.txt"
    "wxwidgets/libpng|${RM_WX_SRC}/src/png/LICENSE"
    "wxwidgets/zlib|${RM_WX_SRC}/src/zlib/LICENSE"
    "wxwidgets/libjpeg|${RM_WX_SRC}/src/jpeg/README"
    "wxwidgets/libtiff|${RM_WX_SRC}/src/tiff/LICENSE.md"
    "wxwidgets/libwebp|${RM_WX_SRC}/3rdparty/libwebp/COPYING"
    "wxwidgets/pcre2|${RM_WX_SRC}/3rdparty/pcre/LICENCE.md"
    "wxwidgets/nanosvg|${RM_WX_SRC}/3rdparty/nanosvg/LICENSE.txt")
  string(REPLACE "|" ";" pair "${pair}")
  list(GET pair 0 dest)
  list(GET pair 1 file)
  if(EXISTS "${file}")
    install(FILES "${file}" DESTINATION "licenses/${dest}")
  else()
    message(WARNING "License file not found, not packaged: ${file}")
  endif()
endforeach()
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/docs/NOTICE.txt"
              "${CMAKE_CURRENT_SOURCE_DIR}/docs/README.txt"
              "${CMAKE_CURRENT_SOURCE_DIR}/docs/UserGuide.html" DESTINATION ".")
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" DESTINATION "." RENAME "LICENSE.txt")
if(MSVC)
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${RM_INSTALL_RUNTIME}")
  set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
  include(InstallRequiredSystemLibraries)
endif()
set(CPACK_PACKAGE_NAME "RiffRider")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_CHECKSUM SHA256)   # writes <package>.zip.sha256 next to the zip: publish both
set(RIFFRIDER_RELEASE_TAG "" CACHE STRING "Suffix for the package file name (empty for a release)")
if(RIFFRIDER_RELEASE_TAG)
  set(CPACK_PACKAGE_FILE_NAME "RiffRider-${PROJECT_VERSION}-${RIFFRIDER_RELEASE_TAG}-${CMAKE_SYSTEM_NAME}-x64")
else()
  set(CPACK_PACKAGE_FILE_NAME "RiffRider-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-x64")
endif()
include(CPack)

# Checks (ctest --test-dir build): American English in every user-visible text (tools/check-american.ps1).
enable_testing()
find_program(RM_PWSH NAMES pwsh powershell)
if(RM_PWSH)
  add_test(NAME american-english
           COMMAND "${RM_PWSH}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-american.ps1")
  # The app's name (RiffRider) everywhere, and no product name the legal department ruled out (tools/check-names.ps1).
  add_test(NAME names
           COMMAND "${RM_PWSH}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-names.ps1")
endif()
# The settings merge from the pre-rename name, on scratch registry keys (never the user's own settings).
add_test(NAME settings-migration COMMAND riffrider --settings-migration-selftest --exit-after 30)
# Deleting/replacing files never logs an error (each would be a message box in the app).
add_test(NAME file-ops COMMAND riffrider --file-ops-selftest --exit-after 30)
