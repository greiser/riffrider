# Module: Focus (called Isolate before round 13): a box of the sound (frequency band x optional stereo window) the player
# tunes by hand, as a source-domain STFT mask, through the mix or a separated part. Owner: isolate piece.
# (src/isolate/eval/ is dev-only Python/PowerShell tooling, never built or shipped.)
list(APPEND RM_SOURCES
  src/isolate/IsolateFilter.h
  src/isolate/IsolateFilter.cpp
  src/isolate/FocusStage.h
  src/isolate/FocusStage.cpp
  src/isolate/FocusMap.h
  src/isolate/FocusMap.cpp
  src/isolate/FocusMapView.h
  src/isolate/FocusMapView.cpp
  src/isolate/IsolatePanel.h
  src/isolate/IsolatePanel.cpp
  src/isolate/IsolateCli.cpp
)
