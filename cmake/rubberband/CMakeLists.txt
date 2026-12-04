# Minimal wrapper: builds Rubber Band Library 4.x (R2 + R3 engines) as a static lib
# from its official single-file compilation unit, then installs headers + libs.
# Used by docs/BUILDING.md:
#   cmake -S cmake/rubberband -B <build dir> -DRB_SRC=<rubberband-4.0.0 source> -DCMAKE_INSTALL_PREFIX=<deps>/rubberband
cmake_minimum_required(VERSION 3.20)
project(rubberband_wrapper CXX)
set(CMAKE_CXX_STANDARD 14)
set(RB_SRC "" CACHE PATH "Rubber Band source dir (the unpacked rubberband-4.0.0 release)")
if(NOT EXISTS "${RB_SRC}/single/RubberBandSingle.cpp")
  message(FATAL_ERROR "Set -DRB_SRC to the unpacked Rubber Band 4.x source (single/RubberBandSingle.cpp not found)")
endif()
add_library(rubberband STATIC "${RB_SRC}/single/RubberBandSingle.cpp")
target_include_directories(rubberband PUBLIC "${RB_SRC}")
set_target_properties(rubberband PROPERTIES DEBUG_POSTFIX "-d"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
if(MSVC)
  target_compile_definitions(rubberband PRIVATE _USE_MATH_DEFINES NOMINMAX)
  target_compile_options(rubberband PRIVATE /fp:fast /W0 /bigobj)
endif()
install(TARGETS rubberband ARCHIVE DESTINATION lib)
install(DIRECTORY "${RB_SRC}/rubberband/" DESTINATION include/rubberband FILES_MATCHING PATTERN "*.h")
install(FILES "${RB_SRC}/COPYING" DESTINATION share/doc/rubberband)
