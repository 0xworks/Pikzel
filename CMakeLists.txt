# 3.30 is the minimum required by NVIDIA NRI (see cmake/Dependencies.cmake).
cmake_minimum_required(VERSION 3.30)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
   message(FATAL_ERROR "In-source builds are not allowed. Configure into a separate directory, for example with a preset: cmake --preset windows-x64-debug")
endif()

project(
   Pikzel
   VERSION 0.1.0
   DESCRIPTION "Pikzel game engine"
   LANGUAGES C CXX
)

# Only the top-level project decides the language standard and output layout.
# If Pikzel is ever consumed as a subproject, the parent stays in control.
if(PROJECT_IS_TOP_LEVEL)
   set(CMAKE_CXX_STANDARD 23)
   set(CMAKE_CXX_STANDARD_REQUIRED ON)
   set(CMAKE_CXX_EXTENSIONS OFF)

   # The engine does not use C++20 modules, so skip the dependency-scanning step CMake
   # would otherwise add to every C++ compile (third-party targets included).
   set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

   # Put every executable (and any DLLs) in one directory so that examples and tools
   # can be run directly from the build tree without copying files around.
   set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
   set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
   set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

   set_property(GLOBAL PROPERTY USE_FOLDERS ON)
endif()

option(PKZL_BUILD_EXAMPLES "Build the example programs" ${PROJECT_IS_TOP_LEVEL})
option(PKZL_BUILD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(PKZL_BUILD_EDITOR "Build the PikzelEd editor" ${PROJECT_IS_TOP_LEVEL})
option(PKZL_BUILD_TOOLS "Build the command-line tools, such as PikzelAssetCompiler" ${PROJECT_IS_TOP_LEVEL})
option(PKZL_BUILD_PLAYER "Build PikzelPlayer, which plays a project as a game without the editor" ${PROJECT_IS_TOP_LEVEL})

# Vulkan support is always built. D3D12 support is optional, and Windows only. With it
# enabled the engine contains both backends, every shader is compiled to both SPIR-V and
# DXIL, and programs choose the graphics API at run time (GraphicsDeviceSettings::api).
# It is off by default because it adds a download (the DirectX Shader Compiler) and
# roughly doubles shader build time.
option(PKZL_ENABLE_D3D12 "Build the D3D12 rendering backend in addition to Vulkan (Windows only)" OFF)
if(PKZL_ENABLE_D3D12 AND NOT WIN32)
   message(FATAL_ERROR "PKZL_ENABLE_D3D12 is only supported on Windows")
endif()

# Precompiled headers speed up building the larger targets (see cmake/PrecompiledHeaders.cmake).
# Turn off to check that every source file includes what it uses.
option(PKZL_USE_PCH "Use precompiled headers for the larger Pikzel targets" ON)

# Profiling with Tracy (see docs/Profiling.md). Off by default: an instrumented program runs a
# profiler thread and listens on a socket, which a normal build has no use for, and timings from
# an unoptimised debug build mislead more than they help. The windows-x64-profile and
# linux-profile presets turn it on in an optimised build. With it off, the PKZL_PROFILE_* macros
# expand to nothing and Tracy is neither downloaded nor linked.
option(PKZL_ENABLE_PROFILING "Instrument the engine for the Tracy profiler" OFF)
# With profiling on, Tracy's tools (the profiler GUI, tracy-capture and tracy-csvexport) are built
# too, from the same Tracy source, so that their versions match, and put in bin beside the
# programs (see cmake/Dependencies.cmake).
include(CMakeDependentOption)
cmake_dependent_option(PKZL_BUILD_TRACY_PROFILER "Build the Tracy profiler GUI, tracy-capture and tracy-csvexport into bin (needs PKZL_ENABLE_PROFILING)" ON "PKZL_ENABLE_PROFILING" OFF)

# AddressSanitizer and UndefinedBehaviorSanitizer (see cmake/CompilerOptions.cmake). The
# linux-sanitize preset turns it on.
option(PKZL_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC or Clang)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerOptions)
include(PrecompiledHeaders)
include(ThirdPartyNotices)
include(Dependencies)
include(Shaders)
include(Dotnet)
include(PlayerFiles)

add_subdirectory(src/Pikzel.Managed)
add_subdirectory(src/Pikzel)
add_subdirectory(src/PikzelAssetPipeline)

# The shared ImGui library is built for anything with a user interface: the editor, and some
# of the examples.
if(PKZL_BUILD_EDITOR OR PKZL_BUILD_EXAMPLES)
   add_subdirectory(src/PikzelImGui)
endif()

if(PKZL_BUILD_EDITOR)
   add_subdirectory(src/PikzelEd)
endif()

if(PKZL_BUILD_PLAYER)
   add_subdirectory(src/PikzelPlayer)
endif()

if(PKZL_BUILD_TOOLS)
   add_subdirectory(tools)
endif()

if(PKZL_BUILD_EXAMPLES)
   add_subdirectory(examples)
endif()

if(PKZL_BUILD_TESTS)
   enable_testing()
   add_subdirectory(tests)
endif()
