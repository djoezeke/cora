include(CMakeParseArguments)

function(cora_add_test target)
    cmake_parse_arguments(CORA_TEST "" "" "SOURCES;LINK_LIBRARIES" ${ARGN})

    if(NOT CORA_TEST_SOURCES)
        message(FATAL_ERROR "cora_add_test(${target}) requires SOURCES")
    endif()

    add_executable("${target}" ${CORA_TEST_SOURCES})
    target_link_libraries("${target}" PRIVATE ${CORA_TEST_LINK_LIBRARIES})
    cora_configure_compiler("${target}")
    set_target_properties("${target}" PROPERTIES FOLDER "Tests")

    if(TARGET Catch2::Catch2WithMain)
        target_link_libraries("${target}" PRIVATE Catch2::Catch2WithMain)
    endif()

    add_test(NAME "${target}" COMMAND "${target}")
endfunction()
