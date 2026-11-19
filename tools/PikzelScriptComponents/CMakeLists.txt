# PikzelScriptComponents writes Pikzel.Managed's C# component wrappers from the engine's
# ComponentRegistry (see Main.cpp). src/Pikzel.Managed/CMakeLists.txt runs it before building the
# managed assembly.

add_executable(PikzelScriptComponents)

target_sources(PikzelScriptComponents PRIVATE Main.cpp)

target_link_libraries(PikzelScriptComponents PRIVATE Pikzel::Pikzel)

pikzel_set_compile_options(PikzelScriptComponents)
set_target_properties(PikzelScriptComponents PROPERTIES FOLDER "Tools")
