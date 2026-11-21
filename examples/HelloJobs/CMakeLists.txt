add_executable(HelloJobs)

target_sources(
   HelloJobs
   PRIVATE
      Main.cpp
)

target_link_libraries(HelloJobs PRIVATE Pikzel::Pikzel)

pikzel_set_compile_options(HelloJobs)
set_target_properties(HelloJobs PROPERTIES FOLDER "Examples")
