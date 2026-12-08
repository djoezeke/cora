# ===================================================================================
# Copyright © 2026 Sackey Ezekiel Etrue
# Distributed under the terms of the Apache License, Version 2.0.
# ===================================================================================

cmake_minimum_required(VERSION 3.16...4.1)

#------------------------------------------------------------------------------------
# Project and version.
#------------------------------------------------------------------------------------

project(Cora VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

option(CORA_ENABLE_WARNINGS "Enable strict compiler warnings" ON)
option(CORA_ENABLE_NATIVE_OPTIMIZATIONS
    "Optimize for the build host (disabled when cross-compiling)" OFF
)
option(CORA_BUILD_TOOLS "Build Cora command-line tools" ON)
option(CORA_BUILD_BENCHMARKS "Build Cora microbenchmarks" OFF)
option(CORA_ENABLE_CLANG_TIDY "Run clang-tidy while compiling" OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin/$<CONFIG>")

#------------------------------------------------------------------------------------
# Platform and compiler configuration.
#------------------------------------------------------------------------------------

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CoraArchitecture)
include(CoraPlatforms)
include(CoraCompilers)
include(CoraAddTest)
include(CoraAddBenchmark)

if(CORA_ENABLE_CLANG_TIDY)
    find_program(CLANG_TIDY_EXECUTABLE NAMES clang-tidy)
    if(NOT CLANG_TIDY_EXECUTABLE)
        message(FATAL_ERROR
            "CORA_ENABLE_CLANG_TIDY is ON, but clang-tidy was not found"
        )
    endif()
    set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXECUTABLE}")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

#------------------------------------------------------------------------------------
# Project subdirectories.
#------------------------------------------------------------------------------------

add_subdirectory(src)
if(CORA_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CORA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CoraConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/CoraConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Cora"
)
write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/CoraConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${PROJECT_BINARY_DIR}/CoraConfig.cmake"
    "${PROJECT_BINARY_DIR}/CoraConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Cora"
)

# ===================================================================================
