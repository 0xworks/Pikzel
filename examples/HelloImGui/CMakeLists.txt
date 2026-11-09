add_executable(HelloImGui)

target_sources(
   HelloImGui
   PRIVATE
      Main.cpp
)

# PikzelImGui brings the engine and Dear ImGui with it.
target_link_libraries(HelloImGui PRIVATE Pikzel::PikzelImGui)

pikzel_set_compile_options(HelloImGui)
set_target_properties(HelloImGui PROPERTIES FOLDER "Examples")
