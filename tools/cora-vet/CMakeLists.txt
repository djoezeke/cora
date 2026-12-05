add_executable(cora-vet main.cpp)
target_link_libraries(cora-vet PRIVATE Cora)
target_compile_features(cora-vet PRIVATE cxx_std_17)
