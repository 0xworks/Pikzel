add_executable(NodeGraph)

# The math and test nodes, and the math compiler, are compiled by the tests and the editor too
# (see MathNodes.h and TestNodes.h).
target_sources(
   NodeGraph
   PRIVATE
      Main.cpp
      MathCompiler.h
      MathCompiler.cpp
      MathNodes.h
      MathNodes.cpp
      TestNodes.h
)

# PikzelImGui brings the engine and Dear ImGui with it.
target_link_libraries(NodeGraph PRIVATE Pikzel::PikzelImGui)

pikzel_set_compile_options(NodeGraph)
set_target_properties(NodeGraph PROPERTIES FOLDER "Examples")
