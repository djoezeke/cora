set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(CORA_DIAG_SOURCES
    Cora/Diag/Diagnostic.cpp
    Cora/Diag/DiagnosticBuilder.cpp
    Cora/Diag/DiagnosticCodes.cpp
    Cora/Diag/DiagnosticEmitter.cpp
    Cora/Diag/DiagnosticEngine.cpp
    Cora/Diag/DiagnosticFlagParser.cpp
)

# The diagnostic layer is self-contained. Keeping it in its own target makes
# it usable by the compiler, tools and tests without pulling in codegen.
add_library(CoraDiag STATIC ${CORA_DIAG_SOURCES})

target_include_directories(CoraDiag
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_compile_features(CoraDiag PUBLIC cxx_std_17)

if (MSVC)
    target_compile_options(CoraDiag PRIVATE /W4 /permissive-)
else()
    target_compile_options(CoraDiag PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(CORA_LEXER_SOURCES
    Cora/Lexer/Lexer.cpp
    Cora/Lexer/Token.cpp
    Cora/Lexer/TokenList.cpp
    Cora/Lexer/Config.cpp
)

add_library(CoraLexer STATIC ${CORA_LEXER_SOURCES})

target_include_directories(CoraLexer
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_compile_features(CoraLexer PUBLIC cxx_std_17)
target_link_libraries(CoraLexer PUBLIC CoraDiag)

if (MSVC)
    target_compile_options(CoraLexer PRIVATE /W4 /permissive-)
else()
    target_compile_options(CoraLexer PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Parser: the Zig-style AST plus the hand-written recursive-descent parser.
#
# Kept as its own target while the legacy AIR/CIR codegen is migrated to the
# new AST, so the front-end can be built and tested in isolation.
# ---------------------------------------------------------------------------
set(CORA_PARSER_SOURCES
    Cora/AST/AST.cpp
    Cora/AST/Node.cpp
    Cora/AST/NodeList.cpp
    Cora/Parser/Parser.cpp
    Cora/Parser/Config.cpp
)

add_library(CoraParser STATIC ${CORA_PARSER_SOURCES})

target_include_directories(CoraParser
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_compile_features(CoraParser PUBLIC cxx_std_17)
target_link_libraries(CoraParser PUBLIC CoraLexer CoraDiag)

if (MSVC)
    target_compile_options(CoraParser PRIVATE /W4 /permissive-)
else()
    target_compile_options(CoraParser PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Third-party TOML parser used by the driver for cora.toml manifests.
add_library(CoraMytoml STATIC
    ${PROJECT_SOURCE_DIR}/deps/mytoml/src/mytoml.cpp
)

target_include_directories(CoraMytoml
    SYSTEM PUBLIC
        ${PROJECT_SOURCE_DIR}/deps/mytoml/include
)

target_compile_features(CoraMytoml PUBLIC cxx_std_17)

if (MSVC)
    target_compile_options(CoraMytoml PRIVATE /W0)
else()
    target_compile_options(CoraMytoml PRIVATE -w)
endif()

set(CORA_LIBRARY_SOURCES
    fmt/Fmt.cpp
    vet/Vet.cpp
    Cora/AIR/AIR.cpp
    Cora/AIR/CFG.cpp
    Cora/CIR/CIR.cpp
    Cora/CodeGen/CBackend.cpp
    Cora/CodeGen/LLVMBackend.cpp
    Cora/Cache/ContentAddressedStorage.cpp
    Cora/Core/Digest.cpp
    Cora/Core/SHA256.cpp
    Cora/Driver/Driver.cpp
    Cora/Driver/Manifest.cpp
    Cora/Frontend/Lower.cpp
    # Cora/Frontend/Frontend.cpp
    Cora/Sema/BorrowChecker.cpp
    Cora/Sema/ComptimeEvaluator.cpp
    Cora/Sema/Monomorphizer.cpp
    Cora/Sema/NameResolver.cpp
    Cora/Sema/PassManager.cpp
    Cora/Sema/Sema.cpp
    Cora/Sema/SymbolTable.cpp
    Cora/Sema/TypeChecker.cpp
    Cora/Sema/Types.cpp
)

add_library(Cora SHARED ${CORA_LIBRARY_SOURCES})

target_include_directories(Cora
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_include_directories(Cora SYSTEM PRIVATE
    ${PROJECT_SOURCE_DIR}/deps/argparse
)

target_compile_features(Cora PUBLIC cxx_std_17)
target_link_libraries(Cora PUBLIC CoraParser CoraDiag CoraLexer CoraMytoml)
set_target_properties(Cora PROPERTIES
    WINDOWS_EXPORT_ALL_SYMBOLS ON
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
)

if (MSVC)
    target_compile_options(Cora PRIVATE /W4 /permissive-)
else()
    target_compile_options(Cora PRIVATE -Wall -Wextra -Wpedantic)
endif()
