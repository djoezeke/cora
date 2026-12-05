add_executable(cora-fmt main.cpp)
target_link_libraries(cora-fmt PRIVATE Cora)
target_compile_features(cora-fmt PRIVATE cxx_std_17)
