#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Printer.h>
#include <Cora/CIR/Reader.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/CIR/Writer.h>
#include <Cora/Driver/Driver.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

TEST_CASE("hello.cora lowers from source through AST to CIR",
          "[cir][lowering][driver]")
{
    const std::string path =
        std::string(CORA_SOURCE_DIR) + "/example/hello.cora";
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    const std::string source{std::istreambuf_iterator<char>(input),
                             std::istreambuf_iterator<char>()};

    cora::ast::AST ast;
    cora::cir::CIR cir;
    std::string error;
    REQUIRE(cora::driver::Driver::lower_source(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE_FALSE(ast.hasErrors());
    REQUIRE(cir.invariants_hold());

    std::string verification_error;
    REQUIRE(cora::cir::Verifier::verify(cir, verification_error));
    REQUIRE(verification_error.empty());

    std::size_t functions = 0;
    std::size_t additions = 0;
    std::size_t returns = 0;
    bool has_source_location = false;
    for (std::size_t index = 0; index < cir.size(); ++index)
    {
        const auto tag = cir.tags[index];
        functions += tag == cora::cir::Inst::Tag::function;
        additions += tag == cora::cir::Inst::Tag::add;
        returns += tag == cora::cir::Inst::Tag::ret;
        has_source_location |= cir.get_src(static_cast<uint32_t>(index)).has_value();
    }
    REQUIRE(functions == 1);
    REQUIRE(additions == 1);
    REQUIRE(returns == 1);
    REQUIRE(has_source_location);
}

TEST_CASE("CIR interned strings remain stable across growth and serialization",
          "[cir][strings][serialization]")
{
    cora::cir::CIR cir;
    const uint32_t first = cir.intern_string("first");
    for (int index = 0; index < 64; ++index)
    {
        (void)cir.intern_string("string-" + std::to_string(index));
    }
    const uint32_t empty = cir.intern_string("");

    REQUIRE(cir.intern_string("first") == first);
    REQUIRE(empty != 0);
    REQUIRE(cir.null_terminated_string(first) == "first");
    REQUIRE(cir.null_terminated_string(empty).empty());

    std::stringstream serialized(std::ios::in | std::ios::out |
                                 std::ios::binary);
    cora::cir::Writer::write(cir, serialized);
    cora::cir::CIR restored;
    cora::cir::Reader::read(restored, serialized);

    REQUIRE(restored.invariants_hold());
    REQUIRE(restored.intern_string("first") == first);
    REQUIRE(restored.intern_string("") == empty);
    REQUIRE(restored.null_terminated_string(first) == "first");
}

TEST_CASE("basic.cora lowers and driver prints CIR",
          "[cir][lowering][driver][basic]")
{
    const std::string path =
        std::string(CORA_SOURCE_DIR) + "/example/basic.cora";
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    const std::string source{std::istreambuf_iterator<char>(input),
                             std::istreambuf_iterator<char>()};

    cora::ast::AST ast;
    cora::cir::CIR cir;
    std::string error;
    REQUIRE(cora::driver::Driver::lower_source(source, ast, cir, error));
    REQUIRE(error.empty());

    std::size_t functions = 0;
    std::size_t loops = 0;
    std::size_t branches = 0;
    std::size_t calls = 0;
    std::size_t address_ofs = 0;
    std::size_t dereferences = 0;
    for (const auto tag : cir.tags)
    {
        functions += tag == cora::cir::Inst::Tag::function;
        loops += tag == cora::cir::Inst::Tag::loop;
        branches += tag == cora::cir::Inst::Tag::condbr;
        calls += tag == cora::cir::Inst::Tag::call;
        address_ofs += tag == cora::cir::Inst::Tag::addr_of;
        dereferences += tag == cora::cir::Inst::Tag::deref;
    }
    REQUIRE(functions == 2);
    REQUIRE(loops == 1);
    REQUIRE(branches >= 2);
    REQUIRE(calls == 1);
    REQUIRE(address_ofs == 1);
    REQUIRE(dereferences == 1);

    std::ostringstream printed_cir;
    cora::cir::Printer::print(cir, printed_cir);
    REQUIRE(printed_cir.str().find("= loop") != std::string::npos);
    REQUIRE(printed_cir.str().find("= addr_of") != std::string::npos);
    REQUIRE(printed_cir.str().find("= deref") != std::string::npos);
    REQUIRE(printed_cir.str().find("= call") != std::string::npos);

    char executable[] = "cora";
    std::string path_arg = path;
    char *argv[] = {executable, path_arg.data()};
    std::ostringstream driver_output;
    std::ostringstream driver_error;
    REQUIRE(cora::driver::Driver{}.run(2, argv, driver_output, driver_error) == 0);
    REQUIRE(driver_error.str().empty());
    REQUIRE(driver_output.str().find("; CIR") != std::string::npos);
    REQUIRE(driver_output.str().find("= function") != std::string::npos);
}
