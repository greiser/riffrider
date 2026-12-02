# Module: shared app shell (entry, main frame, practice tab layout, CLI, logging).
# Owner: app shell / foundation.
list(APPEND RM_SOURCES
  src/app/App.cpp
  src/app/AppContext.h
  src/app/AppContext.cpp
  src/app/Env.h
  src/app/Env.cpp
  src/app/FileOps.h
  src/app/FileOps.cpp
  src/app/Cli.h
  src/app/Cli.cpp
  src/app/Log.h
  src/app/Log.cpp
  src/app/MainFrame.h
  src/app/MainFrame.cpp
  src/app/PracticePanel.h
  src/app/PracticePanel.cpp
  src/app/Screenshot.h
  src/app/Screenshot.cpp
  src/app/Overlay.h
  src/app/Overlay.cpp
  src/app/Startup.h
  src/app/Startup.cpp
)
