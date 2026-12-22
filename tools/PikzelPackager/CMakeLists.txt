# PikzelPackager packages a project as a game that runs without the editor (see Main.cpp). It
# needs no window or graphics device, so it can run on a build machine.

add_executable(PikzelPackager)

target_sources(PikzelPackager PRIVATE Main.cpp)

target_link_libraries(PikzelPackager PRIVATE Pikzel::PikzelAssetPipeline)

# Copies the player and the engine's managed assembly into the package, and builds the scripts
# against that assembly, so both must be built beside it. Without PKZL_BUILD_PLAYER there is no
# player to copy, and the packager says so when it runs.
add_dependencies(PikzelPackager PikzelManaged)
if(TARGET PikzelPlayer)
   add_dependencies(PikzelPackager PikzelPlayer)
endif()

pikzel_set_compile_options(PikzelPackager)
set_target_properties(PikzelPackager PROPERTIES FOLDER "Tools")
