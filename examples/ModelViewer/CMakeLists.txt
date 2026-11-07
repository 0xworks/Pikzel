add_executable(ModelViewer)

target_sources(
   ModelViewer
   PRIVATE
      Main.cpp
)

pikzel_add_shader(ModelViewer Model.slang ENTRY_POINTS VertexMain FragmentMain)

# Imported by Model.slang (slangc finds it next to the importing file, and its depfile
# rebuilds Model.slang's outputs when it changes). Listed only so that it shows in IDEs.
target_sources(ModelViewer PRIVATE Pbr.slang)
set_source_files_properties(Pbr.slang PROPERTIES HEADER_FILE_ONLY ON)

target_link_libraries(ModelViewer PRIVATE Pikzel::Pikzel)

pikzel_set_compile_options(ModelViewer)
set_target_properties(ModelViewer PROPERTIES FOLDER "Examples")
