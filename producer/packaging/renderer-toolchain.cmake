# DXC configures a separate RelWithDebInfo project. Packaged workers don't
# ship its debug sections. Override the Flatpak SDK's inherited -g as well.
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -g0 -DNDEBUG" CACHE STRING "")
set(CMAKE_C_FLAGS_RELWITHDEBINFO "-O2 -g0 -DNDEBUG" CACHE STRING "")
