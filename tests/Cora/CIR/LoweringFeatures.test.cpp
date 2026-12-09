#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/InternPool.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using cora::cir::CIR;
using cora::cir::Inst;
using cora::cir::InstRef;

namespace
{
    std::size_t count_tag(const CIR &cir, Inst::Tag tag)
    {
        std::size_t count = 0;
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            count += cir.tag(InstRef::make(static_cast<std::uint32_t>(index))) ==
                     tag;
        }
        return count;
    }

    bool lower(std::string_view source, cora::ast::AST &ast, CIR &cir,
               std::string &error)
    {
        return cora::driver::Driver::lower_source(source, ast, cir, error);
    }
} // namespace

TEST_CASE("while loops lower break and continue to CFG edges",
          "[cir][lowering][control]")
{
    const std::string_view source = R"(
fn main() -> i32 {
    var sum: i32 = 0;
    var i: i32 = 0;
    while (i < 10) {
        i += 1;
        if (i == 3) {
            continue;
        }
        if (i == 7) {
            break;
        }
        sum += i;
    }
    return sum;
}
)";

    cora::ast::AST ast;
    CIR cir;
    std::string error;
    REQUIRE(lower(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE(count_tag(cir, Inst::Tag::loop) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::condbr) >= 3);
    REQUIRE(count_tag(cir, Inst::Tag::br) >= 2);

    std::string cfg_error;
    REQUIRE(cir.validate_cfg(&cfg_error));
    REQUIRE(cfg_error.empty());
}

TEST_CASE("range-for lowers arrays, len, and indexing",
          "[cir][lowering][range]")
{
    const std::string_view source = R"(
fn main() -> i32 {
    var sum: i32 = 0;
    const xs := [1, 2, 3];
    for (x in xs) {
        sum += x;
    }
    return sum;
}
)";

    cora::ast::AST ast;
    CIR cir;
    std::string error;
    REQUIRE(lower(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE(count_tag(cir, Inst::Tag::loop) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::len) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::index) >= 1);
    REQUIRE(count_tag(cir, Inst::Tag::aggregate_init) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::cast) >= 1);
}

TEST_CASE("struct declarations, initializers, and methods are lowered",
          "[cir][lowering][struct]")
{
    const std::string path =
        std::string(CORA_SOURCE_DIR) + "/example/struct.cora";
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    const std::string source{std::istreambuf_iterator<char>(input),
                             std::istreambuf_iterator<char>()};

    cora::ast::AST ast;
    CIR cir;
    std::string error;
    REQUIRE(lower(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE(count_tag(cir, Inst::Tag::struct_type) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::function) == 2);
    REQUIRE(count_tag(cir, Inst::Tag::field_access) >= 2);
    REQUIRE(count_tag(cir, Inst::Tag::aggregate_init) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::addr_of) == 1);
}

TEST_CASE("defer bodies are emitted at block exit", "[cir][lowering][defer]")
{
    const std::string_view source = R"(
fn main() -> i32 {
    var value: i32 = 0;
    {
        defer value += 1;
        value += 2;
    }
    return value;
}
)";

    cora::ast::AST ast;
    CIR cir;
    std::string error;
    REQUIRE(lower(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE(count_tag(cir, Inst::Tag::add) == 2);
}

TEST_CASE("literal suffixes determine the lowered CIR type",
          "[cir][lowering][literals]")
{
    const std::string_view source = R"(
fn main() -> u32 {
    return 42u32;
}
)";

    cora::ast::AST ast;
    CIR cir;
    std::string error;
    REQUIRE(lower(source, ast, cir, error));
    REQUIRE(error.empty());
    REQUIRE(count_tag(cir, Inst::Tag::int_literal) == 1);
    REQUIRE(count_tag(cir, Inst::Tag::ret) == 1);

    bool found = false;
    for (std::size_t index = 0; index < cir.size(); ++index)
    {
        const InstRef ref = InstRef::make(static_cast<std::uint32_t>(index));
        if (cir.tag(ref) != Inst::Tag::int_literal || cir.data_of(ref) != 42)
        {
            continue;
        }
        const cora::cir::ValueInfo info = cir.value_info_of(ref);
        REQUIRE(info.type != 0);
        REQUIRE(cir.type_display(info.type) == "u32");
        found = true;
    }
    REQUIRE(found);
}

TEST_CASE("an InternPool lets lowering emit resolved symbol references",
          "[cir][lowering][symbols]")
{
    const std::string source = R"(
fn helper() -> i32 {
    return 1;
}

fn main() -> i32 {
    return helper();
}
)";

    cora::ast::AST ast;
    ast.source.assign(source);
    ast.tokens = cora::lexer::Lexer(ast.source).lex();
    cora::parser::Parser parser(ast);
    (void)parser.parse();
    REQUIRE_FALSE(ast.hasErrors());

    cora::support::InternPool pool;
    CIR cir;
    cora::cir::Lowerer lowerer(ast, cir, &pool);
    lowerer.lower();

    REQUIRE(count_tag(cir, Inst::Tag::symbol_ref) >= 1);
    REQUIRE(count_tag(cir, Inst::Tag::symbol) == 0);

    std::string error;
    REQUIRE(cora::cir::Verifier::verify(cir, error));
    REQUIRE(error.empty());
}
