# Module: audio core (engine, decoding, interfaces). Owner: app shell / foundation.
list(APPEND RM_SOURCES
  src/audio/AudioTypes.h
  src/audio/AudioSource.h
  src/audio/Processors.h
  src/audio/AudioDecoder.h
  src/audio/AudioDecoder.cpp
  src/audio/PlaybackEngine.h
  src/audio/PlaybackEngine.cpp
  src/audio/LowLatencyOutput.h
  src/audio/LowLatencyOutput.cpp
  src/audio/miniaudio_impl.c
)
