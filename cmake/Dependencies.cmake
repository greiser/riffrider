# Locates the shared prebuilt dependencies under ${RIFFMASTER_DEPS}:
#   wx/          wxWidgets 3.3.x static libs (Debug+Release), CMake config package
#   rubberband/  Rubber Band Library 4.x static (include/, lib/rubberband[-d].lib)
#   miniaudio/   miniaudio.h (single header, compiled in src/audio/miniaudio_impl.c)

# --- wxWidgets --------------------------------------------------------------
list(PREPEND CMAKE_PREFIX_PATH "${RIFFMASTER_DEPS}/wx")
set(wxWidgets_USE_STATIC ON)
find_package(wxWidgets 3.3 CONFIG REQUIRED COMPONENTS core net base)
message(STATUS "wxWidgets ${wxWidgets_VERSION}")

# --- miniaudio (header-only) -------------------------------------------------
find_path(MINIAUDIO_INCLUDE_DIR miniaudio.h
  PATHS "${RIFFMASTER_DEPS}/miniaudio" NO_DEFAULT_PATH REQUIRED)
add_library(rm_miniaudio INTERFACE)
target_include_directories(rm_miniaudio INTERFACE "${MINIAUDIO_INCLUDE_DIR}")
if(UNIX AND NOT APPLE)
  target_link_libraries(rm_miniaudio INTERFACE dl pthread m)
elseif(APPLE)
  target_link_libraries(rm_miniaudio INTERFACE "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation")
endif()
add_library(rm::miniaudio ALIAS rm_miniaudio)

# --- Rubber Band -------------------------------------------------------------
set(RB_ROOT "${RIFFMASTER_DEPS}/rubberband")
find_path(RUBBERBAND_INCLUDE_DIR rubberband/RubberBandStretcher.h
  PATHS "${RB_ROOT}/include" NO_DEFAULT_PATH REQUIRED)
find_library(RUBBERBAND_LIB_RELEASE NAMES rubberband PATHS "${RB_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(RUBBERBAND_LIB_DEBUG NAMES rubberband-d rubberband PATHS "${RB_ROOT}/lib" NO_DEFAULT_PATH)
add_library(rm::rubberband STATIC IMPORTED)
set_target_properties(rm::rubberband PROPERTIES
  INTERFACE_INCLUDE_DIRECTORIES "${RUBBERBAND_INCLUDE_DIR}"
  IMPORTED_LOCATION "${RUBBERBAND_LIB_RELEASE}"
  IMPORTED_LOCATION_RELEASE "${RUBBERBAND_LIB_RELEASE}"
  IMPORTED_LOCATION_RELWITHDEBINFO "${RUBBERBAND_LIB_RELEASE}"
  IMPORTED_LOCATION_DEBUG "${RUBBERBAND_LIB_DEBUG}")

# --- ONNX Runtime (native stem separation; stems piece) ---------------------
#   onnxruntime/  include/ (C/C++ API + dml_provider_factory.h), lib/onnxruntime.lib,
#                 bin/onnxruntime.dll, onnxruntime_providers_shared.dll, DirectML.dll (Windows)
#   Windows: Microsoft.ML.OnnxRuntime.DirectML + Microsoft.AI.DirectML NuGet packages.
#   macOS / Linux: the official onnxruntime-osx-* / onnxruntime-linux-* release archives
#   (lib/libonnxruntime.dylib|so). Without it the app builds, but cannot separate stems.
set(ORT_ROOT "${RIFFMASTER_DEPS}/onnxruntime")
find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h
  PATHS "${ORT_ROOT}/include" "${ORT_ROOT}/include/onnxruntime" NO_DEFAULT_PATH)
find_library(ONNXRUNTIME_LIB NAMES onnxruntime PATHS "${ORT_ROOT}/lib" NO_DEFAULT_PATH)
if(ONNXRUNTIME_INCLUDE_DIR AND ONNXRUNTIME_LIB)
  add_library(rm_onnxruntime INTERFACE)
  target_include_directories(rm_onnxruntime INTERFACE "${ONNXRUNTIME_INCLUDE_DIR}")
  target_link_libraries(rm_onnxruntime INTERFACE "${ONNXRUNTIME_LIB}")
  target_compile_definitions(rm_onnxruntime INTERFACE RM_HAVE_ONNXRUNTIME=1)
  add_library(rm::onnxruntime ALIAS rm_onnxruntime)
  if(WIN32)
    file(GLOB ONNXRUNTIME_RUNTIME_FILES "${ORT_ROOT}/bin/*.dll")
  else()
    file(GLOB ONNXRUNTIME_RUNTIME_FILES "${ORT_ROOT}/lib/libonnxruntime*")
  endif()
  message(STATUS "ONNX Runtime: ${ONNXRUNTIME_LIB}")
else()
  add_library(rm_onnxruntime INTERFACE)
  target_compile_definitions(rm_onnxruntime INTERFACE RM_HAVE_ONNXRUNTIME=0)
  add_library(rm::onnxruntime ALIAS rm_onnxruntime)
  set(ONNXRUNTIME_RUNTIME_FILES "")
  message(WARNING "ONNX Runtime not found under ${ORT_ROOT}: stem separation will be unavailable")
endif()
