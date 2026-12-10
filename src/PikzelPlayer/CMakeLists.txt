# PikzelPlayer plays a project as a game, in a window of its own, without the editor (see
# Main.cpp). It is what a game ships as.

add_executable(PikzelPlayer)

target_sources(PikzelPlayer PRIVATE Main.cpp)

target_link_libraries(PikzelPlayer PRIVATE Pikzel::Pikzel)

# Runs C# scripts, so needs the engine's managed assembly built.
add_dependencies(PikzelPlayer PikzelManaged)

pikzel_set_compile_options(PikzelPlayer)
