# Locates the shared prebuilt dependencies under ${RIFFMASTER_DEPS}:
#   wx/          wxWidgets 3.3.x static libs (Debug+Release), CMake config package
#   rubberband/  Rubber Band Library 4.x static (include/, lib/rubberband[-d].lib)
#   miniaudio/   miniaudio.h (single header, compiled in src/audio/miniaudio_impl.c)

# --- wxWidgets --------------------------------------------------------------
list(PREPEND CMAKE_PREFIX_PATH "${RIFFMASTER_DEPS}/wx")
set(wxWidgets_USE_STATIC ON)
find_package(wxWidgets 3.3 CONFIG REQUIRED COMPONENTS core base)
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
