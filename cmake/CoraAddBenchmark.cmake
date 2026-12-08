include(CMakeParseArguments)

macro(cora_add_benchmark target)
    cmake_parse_arguments(CORA_BENCHMARK "" "" "SOURCES;LINK_LIBRARIES" ${ARGN})

    if(NOT CORA_BENCHMARK_SOURCES)
        message(FATAL_ERROR "cora_add_benchmark(${target}) requires SOURCES")
    endif()

    add_executable("${target}" ${CORA_BENCHMARK_SOURCES})
    target_link_libraries("${target}" PRIVATE ${CORA_BENCHMARK_LINK_LIBRARIES})
    cora_configure_compiler("${target}")
    set_target_properties("${target}" PROPERTIES FOLDER "Benchmarks")

    if(BUILD_TESTING)
        add_test(NAME "${target}" COMMAND "${target}")
        set_tests_properties("${target}" PROPERTIES LABELS "benchmark")
    endif()
endmacro()
