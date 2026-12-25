# The vendored DXC tree already contains the generated HLSL sources. Comparing
# them to a rolling distribution's clang-format output can fail on whitespace.
# Its separate RelWithDebInfo build also needs no debug sections in a release.
set(HLSL_DISABLE_SOURCE_GENERATION ON CACHE BOOL "")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -DNDEBUG" CACHE STRING "")
set(CMAKE_C_FLAGS_RELWITHDEBINFO "-O2 -DNDEBUG" CACHE STRING "")
