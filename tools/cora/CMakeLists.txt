add_executable(cora src/main.cpp)
target_link_libraries(cora PRIVATE Cora::Compiler)
cora_configure_compiler(cora)
set_target_properties(cora PROPERTIES
    OUTPUT_NAME cora
    FOLDER "Tools"
)

install(TARGETS cora
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
