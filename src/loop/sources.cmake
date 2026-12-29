# Module: loop / region practice. Owner: loop piece.
list(APPEND RM_SOURCES
  src/loop/LoopController.h
  src/loop/LoopController.cpp
  src/loop/LoopControls.h
  src/loop/LoopControls.cpp
  src/loop/LoopLane.h
  src/loop/LoopLane.cpp
  src/loop/LoopSidePanel.h
  src/loop/LoopSidePanel.cpp
  src/loop/LoopStore.h
  src/loop/LoopStore.cpp
  src/loop/SongAnalysis.h
  src/loop/SongAnalysis.cpp
  src/loop/SongSections.h
  src/loop/SongSections.cpp
  src/loop/SongSectionsTrees.inc
  src/loop/SectionNet.h
  src/loop/SectionNet.cpp
  src/loop/LoopSelfTest.cpp
  src/loop/LoopCli.cpp
  src/loop/LoopRange.h
  src/loop/LoopRange.cpp
  src/loop/LoopRangePanel.h
  src/loop/LoopRangePanel.cpp
  src/loop/LoopRangeCheck.cpp
)

# The section network's weights (src/loop/sections-net.bin, written by eval/sections_net_export.py) compiled in.
set(RM_SECTION_NET_BIN "${CMAKE_CURRENT_SOURCE_DIR}/src/loop/sections-net.bin")
set(RM_SECTION_NET_CPP "${CMAKE_CURRENT_BINARY_DIR}/generated/SectionNetBlob.cpp")
add_custom_command(OUTPUT "${RM_SECTION_NET_CPP}"
  COMMAND ${CMAKE_COMMAND} -DIN=${RM_SECTION_NET_BIN} -DOUT=${RM_SECTION_NET_CPP} -DNAME=kSectionNetBlob
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
  DEPENDS "${RM_SECTION_NET_BIN}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedBinary.cmake"
  COMMENT "Embedding the section network weights" VERBATIM)
list(APPEND RM_SOURCES "${RM_SECTION_NET_CPP}")
