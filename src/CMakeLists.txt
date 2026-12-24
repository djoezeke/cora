# Cora libraries are separate targets so consumers can link only the components
# they need. The Cora:: namespace is also used by the install export.

find_package(Threads REQUIRED)

function(cora_add_component component)
    file(GLOB component_sources CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/Cora/${component}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Cora/${component}/Commands/*.cpp"
    )

    if(NOT component_sources)
        message(FATAL_ERROR "No sources found for Cora component ${component}")
    endif()

    set(target "Cora${component}")
    add_library("${target}" ${component_sources})
    add_library("Cora::${component}" ALIAS "${target}")

    target_include_directories("${target}"
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<BUILD_INTERFACE:${CORA_GENERATED_INCLUDE_DIR}>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    target_compile_features("${target}" PUBLIC cxx_std_20)
    set_target_properties("${target}" PROPERTIES
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        EXPORT_NAME "${component}"
        FOLDER "Libraries/Cora"
    )

    cora_configure_compiler("${target}")
    set(CORA_COMPONENT_TARGETS
        ${CORA_COMPONENT_TARGETS} "${target}"
        PARENT_SCOPE
    )
endfunction()

cora_add_component(Support)
cora_add_component(Core)
cora_add_component(Cache)
cora_add_component(Lexer)
cora_add_component(AST)
cora_add_component(Parser)
cora_add_component(CIR)
cora_add_component(AIR)
cora_add_component(AstGen)
cora_add_component(Sema)
cora_add_component(Fmt)
cora_add_component(Driver)

file(GLOB CORA_TOOLS_VET_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Cora/Tools/Vet/*.cpp"
)
if(NOT CORA_TOOLS_VET_SOURCES)
    message(FATAL_ERROR "No sources found for CoraToolsVet")
endif()
add_library(CoraToolsVet ${CORA_TOOLS_VET_SOURCES})
add_library("Cora::ToolsVet" ALIAS CoraToolsVet)
target_include_directories(CoraToolsVet
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CORA_GENERATED_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(CoraToolsVet PUBLIC cxx_std_20)
set_target_properties(CoraToolsVet PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    EXPORT_NAME "ToolsVet"
    FOLDER "Libraries/Cora"
)
cora_configure_compiler(CoraToolsVet)
list(APPEND CORA_COMPONENT_TARGETS CoraToolsVet)

target_link_libraries(CoraToolsVet PUBLIC
    Cora::AIR
    Cora::AST
    Cora::CIR
    Cora::Core
    Cora::Sema
    Cora::Support
)

target_link_libraries(CoraCore PUBLIC Cora::Support Threads::Threads)
target_link_libraries(CoraCache
    PUBLIC
        Cora::Core
        Cora::Support
    PRIVATE
        Cora::blake3
)
target_link_libraries(CoraLexer PUBLIC Cora::Core Cora::Support)
target_link_libraries(CoraAST PUBLIC Cora::Core Cora::Lexer Cora::Support)
target_link_libraries(CoraParser PUBLIC
    Cora::AST Cora::Core Cora::Lexer Cora::Support
)
target_link_libraries(CoraCIR PUBLIC Cora::Cache Cora::Core Cora::Support)
target_link_libraries(CoraAIR PUBLIC
    Cora::CIR Cora::Core Cora::Support
)
target_link_libraries(CoraAstGen PUBLIC
    Cora::AST Cora::CIR Cora::Core Cora::Support
)
target_link_libraries(CoraSema PUBLIC
    Cora::AIR Cora::CIR Cora::Core Cora::Support
)
target_link_libraries(CoraFmt PUBLIC
    Cora::AST
    Cora::Core
    Cora::Parser
    Cora::Support
)
target_link_libraries(CoraDriver PUBLIC
    Cora::AIR
    Cora::AST
    Cora::AstGen
    Cora::CIR
    Cora::Core
    Cora::Fmt
    Cora::Parser
    Cora::Sema
    Cora::Support
    Cora::ToolsVet
    Cora::argparse
)

if(WIN32)
    target_link_libraries(CoraSupport PRIVATE kernel32)
endif()

add_library(CoraCompiler INTERFACE)
add_library(Cora::Compiler ALIAS CoraCompiler)
target_link_libraries(CoraCompiler INTERFACE Cora::Driver)
set_target_properties(CoraCompiler PROPERTIES EXPORT_NAME Compiler)

install(TARGETS ${CORA_COMPONENT_TARGETS} CoraCompiler
    EXPORT CoraTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
install(EXPORT CoraTargets
    FILE CoraTargets.cmake
    NAMESPACE Cora::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Cora"
)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/Cora"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
