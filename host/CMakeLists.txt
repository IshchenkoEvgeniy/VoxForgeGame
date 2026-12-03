add_executable(vfhost main.cpp)
target_link_libraries(vfhost PRIVATE vfengine)
vf_set_compile_options(vfhost)
