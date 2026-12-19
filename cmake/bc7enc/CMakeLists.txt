# Builds bc7enc (see Dependencies.cmake), optimised in every configuration.
#
# The encoder is a tight search that runs millions of times per texture. Unoptimised it is many
# times slower, which would make the debug build's editor and asset compiler painful to use, and
# there is nothing in it for the engine's developers to debug.
#
# This is a directory of its own because MSVC's debug flags include run-time checks (/RTC1),
# which cannot be combined with optimisation, and flags can only be taken away for a whole
# directory, not for one target.

if(MSVC)
   string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
   string(REGEX REPLACE "/O[d012]" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
   string(REGEX REPLACE "/Ob[0123]" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
   string(APPEND CMAKE_CXX_FLAGS_DEBUG " /O2")
else()
   string(APPEND CMAKE_CXX_FLAGS_DEBUG " -O2")
endif()

add_library(bc7enc STATIC "${bc7enc_SOURCE_DIR}/bc7enc.cpp")
add_library(bc7enc::bc7enc ALIAS bc7enc)
target_include_directories(bc7enc SYSTEM PUBLIC "${bc7enc_SOURCE_DIR}")

# The decoder from the same source, for the tests, which check what the encoder made. The engine
# does not need it: the GPU decodes.
add_library(bc7decomp STATIC EXCLUDE_FROM_ALL "${bc7enc_SOURCE_DIR}/bc7decomp.cpp")
add_library(bc7enc::bc7decomp ALIAS bc7decomp)
target_include_directories(bc7decomp SYSTEM PUBLIC "${bc7enc_SOURCE_DIR}")
