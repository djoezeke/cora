# ===================================================================================
# Copyright © 2026 Sackey Ezekiel Etrue
# Distributed under the terms of the Apache License, Version 2.0.
# ===================================================================================

add_library(mylang_rt STATIC
    src/allocator.c
    src/memory_ops.c
    src/panic.c
)

target_include_directories(mylang_rt PUBLIC include)
set_target_properties(mylang_rt PROPERTIES C_STANDARD 11)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mylang_rt PRIVATE
        -ffreestanding
        -fno-builtin
        -Wall
        -Wextra
        -Wpedantic
    )
endif()


# ===================================================================================
