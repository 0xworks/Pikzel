add_executable(ModelViewer)

target_sources(
   ModelViewer
   PRIVATE
      Environment.cpp
      Environment.h
      Main.cpp
)

pikzel_add_shader(ModelViewer Model.slang ENTRY_POINTS VertexMain FragmentMain ShadowVertexMain ShadowFragmentMain)
pikzel_add_shader(ModelViewer Skybox.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(ModelViewer Ibl.slang ENTRY_POINTS EquirectangularToCube HemisphereToCube DownsampleCube PrefilterSpecular ConvolveIrradiance IntegrateBrdf)

# Imported by the shaders above (slangc finds it next to the importing file, and its
# depfile rebuilds their outputs when it changes). Listed only so that it shows in IDEs.
target_sources(ModelViewer PRIVATE Pbr.slang)
set_source_files_properties(Pbr.slang PROPERTIES HEADER_FILE_ONLY ON)

target_link_libraries(ModelViewer PRIVATE Pikzel::Pikzel)

pikzel_set_compile_options(ModelViewer)
set_target_properties(ModelViewer PROPERTIES FOLDER "Examples")
