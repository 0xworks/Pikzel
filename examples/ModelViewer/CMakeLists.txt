add_executable(ModelViewer)

target_sources(
   ModelViewer
   PRIVATE
      Main.cpp
)

pikzel_add_shader(ModelViewer Model.slang ENTRY_POINTS VertexMain FragmentMain)

target_link_libraries(ModelViewer PRIVATE Pikzel::Pikzel)

pikzel_set_compile_options(ModelViewer)
set_target_properties(ModelViewer PROPERTIES FOLDER "Examples")
