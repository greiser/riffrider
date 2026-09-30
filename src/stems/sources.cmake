# Module: stems tab + separation + stem mixer. Owner: stems piece.
# (src/stems/python/ is copied next to the executable at build time.)
list(APPEND RM_SOURCES
  src/stems/StemCache.h
  src/stems/StemCache.cpp
  src/stems/StemMixer.h
  src/stems/StemMixer.cpp
  src/stems/StemMixerView.h
  src/stems/StemMixerView.cpp
  src/stems/SeparationJob.h
  src/stems/SeparationJob.cpp
  src/stems/StemsPanel.h
  src/stems/StemsPanel.cpp
  src/stems/StemsCli.cpp
)
