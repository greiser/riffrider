# Module: stems tab + native separation + stem mixer. Owned by: stems piece.
# (src/stems/models/ - the separation graphs - is copied next to the executable at build time;
#  src/stems/export/ and src/stems/eval/ are dev-only Python tools, never built or shipped.)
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
  src/stems/StemExport.h
  src/stems/StemExport.cpp
  src/stems/StemExportDialog.h
  src/stems/StemExportDialog.cpp
  src/stems/FlacWriter.h
  src/stems/FlacWriter.cpp
  src/stems/native/Stft.h
  src/stems/native/Stft.cpp
  src/stems/native/TorchCheckpoint.h
  src/stems/native/TorchCheckpoint.cpp
  src/stems/native/ModelStore.h
  src/stems/native/ModelStore.cpp
  src/stems/native/Separator.h
  src/stems/native/Separator.cpp
  src/stems/native/Recipe.h
  src/stems/native/Recipe.cpp
)
