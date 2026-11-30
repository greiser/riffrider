# Module: Isolate solo (frequency band + optional stereo window, source-domain STFT mask). Owner: isolate piece.
# (src/isolate/eval/ is dev-only Python/PowerShell tooling, never built or shipped.)
list(APPEND RM_SOURCES
  src/isolate/IsolateFilter.h
  src/isolate/IsolateFilter.cpp
  src/isolate/SoloFit.h
  src/isolate/SoloFit.cpp
  src/isolate/GuitarShare.h
  src/isolate/GuitarShare.cpp
  src/isolate/GuitarShareTrees.inc
  src/isolate/SoloMap.h
  src/isolate/SoloMap.cpp
  src/isolate/GuessCoef.inc
  src/isolate/IsolateMapView.h
  src/isolate/IsolateMapView.cpp
  src/isolate/IsolatePanel.h
  src/isolate/IsolatePanel.cpp
  src/isolate/IsolateCli.cpp
)
