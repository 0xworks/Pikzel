# .NET: C# scripting (see docs/Scripting.md).
#
# The engine hosts the .NET runtime to run C# scripts. Building it needs the .NET SDK, for
# two things:
#
#  - The `dotnet` command, which builds the engine's managed assembly (src/Pikzel.Managed).
#  - nethost, the small library a native program uses to find the installed .NET runtime
#    (its hostfxr library). nethost is not a NuGet package or a FetchContent download: it
#    ships in the SDK's app host pack, as a static library with the hosting headers beside it:
#       <dotnet root>/packs/Microsoft.NETCore.App.Host.<rid>/<version>/runtimes/<rid>/native/
#    That directory also holds hostfxr.h and coreclr_delegates.h, which declare the functions
#    the engine calls once nethost has found hostfxr.
#
# nethost is linked statically (libnethost), so there is no nethost DLL to copy next to every
# executable. It only finds hostfxr; hostfxr and the runtime itself are loaded from the
# machine's .NET installation at run time, so a program needs a .NET 10 (or later) runtime
# installed to run scripts.
#
# The newest app host pack installed is used, whatever its version. nethost's only function,
# get_hostfxr_path, and the hostfxr functions the engine calls have been stable since .NET 5,
# and finding hostfxr does not depend on which runtime the managed assembly targets: hostfxr
# chooses the runtime from the assembly's runtimeconfig.json.

if(DEFINED ENV{DOTNET_ROOT})
   set(dotnetHints "$ENV{DOTNET_ROOT}")
endif()
find_program(PKZL_DOTNET_EXECUTABLE dotnet HINTS ${dotnetHints})
if(NOT PKZL_DOTNET_EXECUTABLE)
   message(FATAL_ERROR "The .NET SDK was not found. Pikzel needs the .NET 10 SDK (or later) to build its C# scripting support: install it from https://dotnet.microsoft.com/download, or set DOTNET_ROOT to its location.")
endif()

# On Linux and macOS, dotnet on the PATH is usually a symbolic link into the installation.
file(REAL_PATH "${PKZL_DOTNET_EXECUTABLE}" dotnetExecutable)
cmake_path(GET dotnetExecutable PARENT_PATH PKZL_DOTNET_ROOT)

# The runtime identifier of the platform being built for, which names the app host pack.
if(WIN32)
   set(dotnetOs "win")
elseif(APPLE)
   set(dotnetOs "osx")
else()
   set(dotnetOs "linux")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
   set(dotnetArch "x64")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
   set(dotnetArch "arm64")
else()
   message(FATAL_ERROR "C# scripting does not support the ${CMAKE_SYSTEM_PROCESSOR} processor")
endif()
set(dotnetRid "${dotnetOs}-${dotnetArch}")

file(GLOB hostPackVersions LIST_DIRECTORIES true "${PKZL_DOTNET_ROOT}/packs/Microsoft.NETCore.App.Host.${dotnetRid}/*")
if(NOT hostPackVersions AND dotnetOs STREQUAL "linux")
   # Linux distributions that build .NET themselves name the pack after the distribution, such as
   # ubuntu.26.04-x64, rather than linux-x64.
   file(GLOB distributionPacks LIST_DIRECTORIES true "${PKZL_DOTNET_ROOT}/packs/Microsoft.NETCore.App.Host.*-${dotnetArch}")
   if(distributionPacks)
      list(GET distributionPacks 0 distributionPack)
      string(REGEX REPLACE "^.*/Microsoft\\.NETCore\\.App\\.Host\\." "" dotnetRid "${distributionPack}")
      file(GLOB hostPackVersions LIST_DIRECTORIES true "${distributionPack}/*")
   endif()
endif()
list(SORT hostPackVersions COMPARE NATURAL ORDER DESCENDING)
list(LENGTH hostPackVersions hostPackCount)
if(hostPackCount EQUAL 0)
   message(FATAL_ERROR "The .NET app host pack for ${dotnetRid} was not found in ${PKZL_DOTNET_ROOT}/packs. It comes with the .NET SDK; install the .NET 10 SDK (or later).")
endif()
list(GET hostPackVersions 0 hostPack)
set(nethostDirectory "${hostPack}/runtimes/${dotnetRid}/native")

if(WIN32)
   set(nethostLibrary "${nethostDirectory}/libnethost.lib")
else()
   set(nethostLibrary "${nethostDirectory}/libnethost.a")
endif()
if(NOT EXISTS "${nethostLibrary}" OR NOT EXISTS "${nethostDirectory}/hostfxr.h")
   message(FATAL_ERROR "nethost was not found in ${nethostDirectory}")
endif()
message(STATUS "Using nethost from ${nethostDirectory}")

add_library(nethost STATIC IMPORTED GLOBAL)
add_library(Dotnet::nethost ALIAS nethost)
set_target_properties(
   nethost
   PROPERTIES
      IMPORTED_LOCATION "${nethostLibrary}"
      INTERFACE_INCLUDE_DIRECTORIES "${nethostDirectory}"
      # Without this, nethost.h declares get_hostfxr_path as imported from nethost.dll.
      INTERFACE_COMPILE_DEFINITIONS NETHOST_USE_AS_STATIC
)
if(NOT WIN32)
   # hostfxr is loaded with dlopen.
   set_property(TARGET nethost PROPERTY INTERFACE_LINK_LIBRARIES ${CMAKE_DL_LIBS})
endif()

# pikzel_add_dotnet_project(<target> PROJECT <csproj> OUTPUT_DIRECTORY <dir> SOURCES <files>...
#                           [PROPERTIES <name=value>...] [DEPENDS <targets>...])
#
# Adds a target that builds a C# project with `dotnet build`, putting the assembly in
# OUTPUT_DIRECTORY. The project's intermediate files go into the build tree rather than next to
# the sources. SOURCES are the files the build depends on: MSBuild compiles every .cs file in
# the project's directory, but CMake has to be told which ones to watch. PROPERTIES are passed
# to MSBuild (-property:name=value). DEPENDS are targets built first, such as the assembly this
# one references; the project is rebuilt whenever they are.
function(pikzel_add_dotnet_project target)
   cmake_parse_arguments(PARSE_ARGV 1 arg "" "PROJECT;OUTPUT_DIRECTORY" "SOURCES;PROPERTIES;DEPENDS")

   set(propertyArguments "")
   foreach(property IN LISTS arg_PROPERTIES)
      list(APPEND propertyArguments "-property:${property}")
   endforeach()

   # A dependency's stamp (see below) changes whenever it is rebuilt, so depending on it rebuilds
   # this project too.
   set(dependencyStamps "")
   foreach(dependency IN LISTS arg_DEPENDS)
      get_target_property(dependencyStamp ${dependency} PKZL_DOTNET_STAMP)
      list(APPEND dependencyStamps "${dependencyStamp}" ${dependency})
   endforeach()

   cmake_path(GET arg_PROJECT STEM LAST_ONLY projectName)
   set(intermediateDirectory "${CMAKE_CURRENT_BINARY_DIR}/${projectName}/obj/")
   set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${projectName}/${projectName}.stamp")

   # dotnet leaves MSBuild and compiler server processes running after a build, to make the next
   # one faster. They inherit the build's output handles, so Ninja would wait for them to exit
   # before finishing; --disable-build-servers stops them being started.
   #
   # MSBuild only rewrites the assembly when its inputs change, so its timestamp cannot tell
   # CMake whether the build is up to date. A stamp file, touched after every build, does that.
   add_custom_command(
      OUTPUT "${stamp}"
      COMMAND "${PKZL_DOTNET_EXECUTABLE}" build "${arg_PROJECT}" --nologo --disable-build-servers --verbosity quiet --configuration $<IF:$<CONFIG:Debug>,Debug,Release> --output "${arg_OUTPUT_DIRECTORY}" "-property:BaseIntermediateOutputPath=${intermediateDirectory}" ${propertyArguments}
      COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
      DEPENDS "${arg_PROJECT}" ${arg_SOURCES} ${dependencyStamps}
      COMMENT "Building ${projectName} with dotnet"
      VERBATIM
   )
   add_custom_target(${target} ALL DEPENDS "${stamp}" SOURCES "${arg_PROJECT}" ${arg_SOURCES})
   set_target_properties(${target} PROPERTIES PKZL_DOTNET_STAMP "${stamp}")
endfunction()
