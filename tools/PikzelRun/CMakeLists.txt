# PikzelRun plays a project's scene without the editor (see Main.cpp). It needs no window or
# graphics device, so it can check on a build machine that a game still plays through.

add_executable(PikzelRun)

target_sources(PikzelRun PRIVATE Main.cpp)

target_link_libraries(PikzelRun PRIVATE Pikzel::PikzelAssetPipeline)

# Runs C# scripts, so needs the engine's managed assembly built.
add_dependencies(PikzelRun PikzelManaged)

pikzel_set_compile_options(PikzelRun)
set_target_properties(PikzelRun PROPERTIES FOLDER "Tools")
