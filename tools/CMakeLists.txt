add_subdirectory(cora)
add_subdirectory(cora-fmt)
add_subdirectory(cora-vet)

foreach(CORA_TOOL_TARGET cora cora-fmt cora-vet)
    set_target_properties(${CORA_TOOL_TARGET} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
    )
endforeach()

install(TARGETS Cora cora cora-fmt cora-vet
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
    ARCHIVE DESTINATION lib
)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/Cora"
    DESTINATION include
)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/cora/fmt"
        "${PROJECT_SOURCE_DIR}/include/cora/vet"
    DESTINATION include/cora
)

if (UNIX AND NOT APPLE)
    set_target_properties(Cora cora cora-fmt cora-vet PROPERTIES
        INSTALL_RPATH "$ORIGIN"
    )
elseif (APPLE)
    set_target_properties(Cora cora cora-fmt cora-vet PROPERTIES
        INSTALL_RPATH "@loader_path"
    )
endif()
