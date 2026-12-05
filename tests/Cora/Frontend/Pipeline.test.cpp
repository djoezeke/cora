#include <Cora/AIR/AIR.h>
#include <Cora/AIR/CFG.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CodeGen/CBackend.h>
#include <Cora/CodeGen/LLVMBackend.h>
#include <Cora/Frontend/Lower.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/SourceManager.h>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using cora::core::FileID;
    using cora::core::SourceManager;
    using cora::parser::Parser;

    class Program final
    {
    public:
        void add(std::string name, std::string source)
        {
            const FileID id =
                m_sources.add_virtual_file(std::move(name), std::move(source));
            const auto *source_file = m_sources.get_file(id);
            REQUIRE(source_file != nullptr);
            cora::ast::AST ast;
            ast.file_id = id;
            ast.source.assign(source_file->GetContent());
            ast.tokens = cora::lexer::Lexer(ast.source).lex();
            {
                Parser parser(ast);
                (void)parser.parse();
            }
            m_files.push_back(std::move(ast));
        }

        [[nodiscard]] cora::frontend::LowerResult lower() const
        {
            std::vector<cora::frontend::SourceUnit> units;
            units.reserve(m_files.size());
            for (const cora::ast::AST &ast : m_files)
            {
                cora::frontend::SourceUnit unit;
                unit.ast = &ast;
                unit.path = "test.cora";
                unit.module_name = "test";
                unit.file_id = ast.file_id;
                units.push_back(std::move(unit));
            }
            return cora::frontend::lower(units);
        }

        [[nodiscard]] const std::vector<cora::ast::AST> &files() const noexcept
        {
            return m_files;
        }

    private:
        SourceManager m_sources;
        std::vector<cora::ast::AST> m_files;
    };

    [[nodiscard]] const cora::cir::Body *findBody(
        const cora::cir::CIR &module, const std::string &name)
    {
        for (const cora::cir::Body &body : module.bodies)
        {
            if (body.is_function && body.name == name)
                return &body;
        }
        return nullptr;
    }
} // namespace

TEST_CASE("frontend lowers modules, calls, and control flow into CIR",
          "[frontend][lower]")
{
    Program program;
    program.add("calc.cora", R"(
pub func add(a: u32, b: u32) -> u32 {
    return a + b;
}
)");
    program.add("main.cora", R"(
import "calc";

pub func main() -> u32 {
    let a := add(3, 2);
    if (a != 5) {
        return 1;
    }
    return 0;
}
)");

    const cora::frontend::LowerResult lowered = program.lower();
    REQUIRE(lowered.ok());
    REQUIRE(findBody(lowered.cir, "main") != nullptr);
    REQUIRE(findBody(lowered.cir, "add") != nullptr);

    const cora::cir::Body *add = findBody(lowered.cir, "add");
    REQUIRE(add != nullptr);
    REQUIRE(add->params.size() == 2);
    REQUIRE(add->return_type != cora::cir::TNull);

    const cora::cir::Body *main = findBody(lowered.cir, "main");
    REQUIRE(main != nullptr);

    bool saw_call = false;
    for (std::size_t index = 0; index < main->insts.size(); ++index)
    {
        const cora::cir::Inst instruction = main->insts[index];
        if (instruction.tag != cora::cir::Tag::Call)
            continue;
        saw_call = true;
        REQUIRE(instruction.type_ref == add->return_type);
        REQUIRE(lowered.cir.extraList(*main, instruction.extra,
                                      instruction.extra_count)
                    .count == 2);
    }
    REQUIRE(saw_call);
}

TEST_CASE("CFG AIR verifies and drives both portable backends",
          "[frontend][air][codegen]")
{
    Program program;
    program.add("main.cora", R"(
pub func main() -> u32 {
    let a := add(3, 2);
    if (a != 5) {
        return 1;
    }
    return 0;
}

pub func add(a: u32, b: u32) -> u32 {
    return a + b;
}
)");

    const cora::frontend::LowerResult lowered = program.lower();
    REQUIRE(lowered.ok());

    const cora::air::CfgModule cfg = cora::air::lowerToCfg(lowered.cir);
    std::string error;
    REQUIRE(cora::air::verify(cfg, &error));
    REQUIRE(error.empty());
    REQUIRE(cfg.functions.size() == 2);

    const std::string llvm =
        cora::codegen::LLVMBackend{}.generate(lowered.cir, cfg);
    REQUIRE(llvm.find("define i32 @main()") != std::string::npos);
    REQUIRE(llvm.find("define i32 @add(i32 %v1, i32 %v2)") !=
            std::string::npos);
    REQUIRE(llvm.find("call i32 @add(i32 3, i32 2)") != std::string::npos);
    REQUIRE(llvm.find("icmp ne i32") != std::string::npos);

    const cora::air::AIRModule legacy =
        cora::air::SemanticAnalyzer{}.analyze(lowered.cir);
    REQUIRE(legacy.verified);
    const std::string c =
        cora::codegen::CBackend{}.generate(lowered.cir, legacy);
    REQUIRE(c.find("int main(void)") != std::string::npos);
    REQUIRE(c.find("uint32_t add(uint32_t a, uint32_t b)") !=
            std::string::npos);
    REQUIRE(c.find("return (a + b);") != std::string::npos);
}

TEST_CASE("frontend lowers struct methods for C and LLVM backends",
          "[frontend][codegen][struct]")
{
    Program program;
    program.add("vec.cora", R"(
pub struct Vec2 {
    x: u32,
    y: u32,

    pub func init(x: u32, y: u32) -> Vec2 {
        return {x: x, y: y};
    }

    pub func get_x(self: Vec2) -> u32 {
        return self.x;
    }
}
)");
    program.add("main.cora", R"(
pub func main() -> u32 {
    let value := Vec2::init(7, 9);
    if (value.get_x() != 7) {
        return 1;
    }
    return 0;
}
)");

    const cora::frontend::LowerResult lowered = program.lower();
    REQUIRE(lowered.ok());

    const cora::air::AIRModule legacy =
        cora::air::SemanticAnalyzer{}.analyze(lowered.cir);
    REQUIRE(legacy.verified);
    const std::string c =
        cora::codegen::CBackend{}.generate(lowered.cir, legacy);
    REQUIRE(c.find("typedef struct Vec2") != std::string::npos);
    REQUIRE(c.find("return (Vec2){.x = x, .y = y};") != std::string::npos);
    REQUIRE(c.find("get_x(value)") != std::string::npos);

    const cora::air::CfgModule cfg = cora::air::lowerToCfg(lowered.cir);
    REQUIRE(cfg.verified);
    const std::string llvm =
        cora::codegen::LLVMBackend{}.generate(lowered.cir, cfg);
    REQUIRE(llvm.find("%struct.Vec2 = type { i32, i32 }") !=
            std::string::npos);
    REQUIRE(llvm.find("insertvalue %struct.Vec2") != std::string::npos);
    REQUIRE(llvm.find("extractvalue %struct.Vec2") != std::string::npos);
}

TEST_CASE("frontend reports unresolved calls", "[frontend][lower]")
{
    Program program;
    program.add("main.cora", R"(
pub func main() -> u32 {
    return missing(1);
}
)");

    const cora::frontend::LowerResult lowered = program.lower();
    REQUIRE_FALSE(lowered.ok());
    REQUIRE(lowered.errors.size() == 1);
    REQUIRE(lowered.errors.front().find("missing") != std::string::npos);
}
