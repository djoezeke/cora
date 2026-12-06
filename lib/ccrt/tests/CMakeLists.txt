# ===================================================================================
# Copyright © 2026 Sackey Ezekiel Etrue
# Distributed under the terms of the Apache License, Version 2.0.
# ===================================================================================

add_executable(unit_tests
    test.cpp
)

target_link_libraries(unit_tests PRIVATE
    ccrt
    Catch2::Catch2WithMain
)

catch_discover_tests(unit_tests)

# Guardrail Test: Verify libccrt.a has 0 bytes of static RAM (.data + .bss)
find_program(SIZE_TOOL NAMES size llvm-size)
if(SIZE_TOOL)
    add_test(
        NAME runtime_zero_static_ram
        COMMAND ${CMAKE_COMMAND} -P "${CMAKE_SOURCE_DIR}/cmake/CheckRuntimeSize.cmake"
                "$<TARGET_FILE:ccrt>" "${SIZE_TOOL}"
    )
endif()

# ===================================================================================
