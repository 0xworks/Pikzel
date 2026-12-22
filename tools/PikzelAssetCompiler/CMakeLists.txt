# PikzelAssetCompiler compiles a project's source assets without the editor (see Main.cpp).
# It needs no window or graphics device, so it can run on a build machine.

add_executable(PikzelAssetCompiler)

target_sources(PikzelAssetCompiler PRIVATE Main.cpp)

target_link_libraries(PikzelAssetCompiler PRIVATE Pikzel::PikzelAssetPipeline)

pikzel_set_compile_options(PikzelAssetCompiler)
set_target_properties(PikzelAssetCompiler PROPERTIES FOLDER "Tools")
