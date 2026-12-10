#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Support/Compilation.h>
#include <Cora/Support/CompUnit.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/Module.h>
#include <Cora/Support/SourceManager.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using cora::CompUnit;
using cora::CompUnitStatus;
using cora::Compilation;
using cora::CompilationOptions;
using cora::Module;

TEST_CASE("Compilation compiles a virtual root through every phase",
          "[support][compilation]")
{
    Compilation compilation;
    const auto id = compilation.add_virtual_input(
        "proj/main.cora", "fn main() -> i32 { return 7; }\n");
    REQUIRE(id != cora::core::INVALID_FILE_ID);
    REQUIRE(compilation.roots() == std::vector<cora::core::FileID>{id});

    std::string error;
    REQUIRE(compilation.compile(error));
    REQUIRE(error.empty());
    REQUIRE_FALSE(compilation.diagnostics()->has_errors());
    REQUIRE(compilation.all_ok());

    const CompUnit::File *file = compilation.unit().get(id);
    REQUIRE(file != nullptr);
    REQUIRE(file->status == CompUnitStatus::Verified);
    REQUIRE(file->has_tree());
    REQUIRE(file->has_cir());
    REQUIRE_FALSE(file->cir.empty());
    REQUIRE(file->cir.source_file_id == id);
    REQUIRE(file->module != nullptr);
    REQUIRE(file->module->is_root());
    REQUIRE(file->module->root_file() == id);
    REQUIRE(file->stat.is_valid());

    const std::uint64_t revision = file->revision;
    REQUIRE(compilation.compile(error));
    REQUIRE(compilation.unit().get(id)->revision == revision);
}

TEST_CASE("Compilation resolves imports and orders dependencies",
          "[support][compilation][imports]")
{
    Compilation compilation;
    const auto dependency = compilation.unit().add_virtual_file(
        "proj/b.cora", "fn b() -> i32 { return 2; }\n");
    const auto root = compilation.add_virtual_input(
        "proj/a.cora",
        "import \"b.cora\";\nfn a() -> i32 { return b(); }\n");
    REQUIRE(dependency != cora::core::INVALID_FILE_ID);
    REQUIRE(root != cora::core::INVALID_FILE_ID);

    std::string error;
    REQUIRE(compilation.compile(error));
    REQUIRE(error.empty());

    const CompUnit::File *root_file = compilation.unit().get(root);
    REQUIRE(root_file != nullptr);
    REQUIRE(root_file->imports ==
            std::vector<cora::core::FileID>{dependency});
    REQUIRE(root_file->import_names ==
            std::vector<std::string>{"b.cora"});
    REQUIRE(root_file->import_requests.size() == 1);
    REQUIRE(root_file->import_requests.front().span.is_valid());

    const std::vector<cora::core::FileID> order =
        compilation.unit().topological_order({root});
    REQUIRE(order.size() == 2);
    REQUIRE(order.front() == dependency);
    REQUIRE(order.back() == root);

    const auto edges =
        compilation.pool()->dependencies_of(root);
    REQUIRE(edges.size() == 1);
    REQUIRE(edges.front().to == dependency);
}

TEST_CASE("CompUnit exposes staged parse, import, and compile phases",
          "[support][compunit][imports]")
{
    Compilation compilation;
    const auto dependency = compilation.unit().add_virtual_file(
        "phases/b.cora", "fn b() -> i32 { return 2; }\n");
    const auto root = compilation.add_virtual_input(
        "phases/a.cora",
        "import \"b.cora\";\nfn a() -> i32 { return b(); }\n");

    std::string error;
    REQUIRE(compilation.unit().parse_file(root, error));
    REQUIRE(error.empty());
    REQUIRE(compilation.unit().get(root)->status == CompUnitStatus::Parsed);

    const std::vector<cora::core::FileID> imports =
        compilation.unit().resolve_imports(root, error);
    REQUIRE(error.empty());
    REQUIRE(imports == std::vector<cora::core::FileID>{dependency});
    REQUIRE(compilation.unit().get(root)->imports == imports);

    REQUIRE(compilation.unit().compile_file(root, error));
    REQUIRE(error.empty());
    REQUIRE(compilation.unit().get(root)->status == CompUnitStatus::Verified);
    REQUIRE(compilation.unit().get(dependency)->status ==
            CompUnitStatus::Verified);
    REQUIRE_FALSE(compilation.unit().get(root)->cir.empty());
}

TEST_CASE("Compilation retains selected import symbols",
          "[support][compilation][imports]")
{
    Compilation compilation;
    const auto dependency = compilation.unit().add_virtual_file(
        "proj/sel_b.cora", "fn b() -> i32 { return 2; }\n");
    const auto root = compilation.add_virtual_input(
        "proj/sel_a.cora",
        "import \"sel_b.cora::{unused}\";\n"
        "fn a() -> i32 { return b(); }\n");
    REQUIRE(dependency != cora::core::INVALID_FILE_ID);

    std::string error;
    REQUIRE(compilation.compile(error));
    const CompUnit::File *root_file = compilation.unit().get(root);
    REQUIRE(root_file != nullptr);
    REQUIRE(root_file->import_requests.size() == 1);
    REQUIRE(root_file->import_requests.front().module == "sel_b.cora");
    REQUIRE(root_file->import_requests.front().symbols ==
            std::vector<std::string>{"unused"});

    const auto selected = compilation.pool()->intern_symbol("unused");
    REQUIRE(std::find(root_file->dependencies.begin(),
                      root_file->dependencies.end(),
                      selected) != root_file->dependencies.end());
}

TEST_CASE("Lowering range-checks suffixed integer literals",
          "[support][compilation][literals]")
{
    Compilation good;
    good.add_virtual_input("ranges/ok.cora",
                           "fn ok() -> u8 { return 255u8; }\n");
    std::string error;
    REQUIRE(good.compile(error));
    REQUIRE(error.empty());

    Compilation too_large;
    too_large.add_virtual_input("ranges/bad.cora",
                                "fn bad() -> u8 { return 256u8; }\n");
    REQUIRE_FALSE(too_large.compile(error));
    REQUIRE(error.find("out of range") != std::string::npos);

    Compilation negative_minimum;
    negative_minimum.add_virtual_input(
        "ranges/min.cora", "fn min() -> i8 { return -128i8; }\n");
    REQUIRE(negative_minimum.compile(error));
    REQUIRE(error.empty());

    Compilation negative_i64_minimum;
    negative_i64_minimum.add_virtual_input(
        "ranges/min64.cora",
        "fn min64() -> i64 { return -9223372036854775808; }\n");
    REQUIRE(negative_i64_minimum.compile(error));
    REQUIRE(error.empty());

    Compilation unsigned_64;
    unsigned_64.add_virtual_input(
        "ranges/u64.cora",
        "fn big() -> u64 { return 9223372036854775808u64; }\n");
    REQUIRE_FALSE(unsigned_64.compile(error));
    REQUIRE(error.find("out of range") != std::string::npos);
}

TEST_CASE("Compilation invalidates transitive dependents incrementally",
          "[support][compilation][incremental]")
{
    Compilation compilation;
    const auto dependency = compilation.unit().add_virtual_file(
        "proj/b.cora", "fn b() -> i32 { return 2; }\n");
    const auto root = compilation.add_virtual_input(
        "proj/a.cora",
        "import \"b.cora\";\nfn a() -> i32 { return b(); }\n");

    std::string error;
    REQUIRE(compilation.compile(error));
    const std::uint64_t root_revision =
        compilation.unit().get(root)->revision;

    REQUIRE(compilation.update_file(
        dependency, "fn b() -> i32 { return 3; }\n"));
    const CompUnit::File *dependency_file = compilation.unit().get(dependency);
    const CompUnit::File *root_file = compilation.unit().get(root);
    REQUIRE(dependency_file->dirty);
    REQUIRE(dependency_file->status == CompUnitStatus::Loaded);
    REQUIRE(root_file->dirty);
    REQUIRE(root_file->status == CompUnitStatus::Parsed);

    REQUIRE(compilation.compile(error));
    REQUIRE(compilation.unit().get(dependency)->status ==
            CompUnitStatus::Verified);
    REQUIRE(compilation.unit().get(root)->status ==
            CompUnitStatus::Verified);
    REQUIRE(compilation.unit().get(root)->revision > root_revision);
}

TEST_CASE("Compilation reports rich parse and import diagnostics",
          "[support][compilation][diagnostics]")
{
    Compilation compilation;
    const auto bad = compilation.add_virtual_input(
        "bad.cora", "fn main( {\n");
    std::string error;
    REQUIRE_FALSE(compilation.compile(error));
    REQUIRE_FALSE(error.empty());
    REQUIRE(compilation.diagnostics()->has_errors());

    const CompUnit::File *bad_file = compilation.unit().get(bad);
    REQUIRE(bad_file != nullptr);
    REQUIRE(bad_file->status == CompUnitStatus::Failed);
    REQUIRE_FALSE(bad_file->diagnostics.empty());
    REQUIRE(bad_file->diagnostics.front().severity() ==
            cora::diag::Severity::Error);
    REQUIRE(bad_file->diagnostics.front().span().is_valid());

    Compilation missing;
    const auto importer = missing.add_virtual_input(
        "missing.cora", "import \"nope.cora\";\nfn main() {}\n");
    std::string missing_error;
    REQUIRE_FALSE(missing.compile(missing_error));
    REQUIRE(missing_error.find("cannot resolve import") != std::string::npos);
    const CompUnit::File *missing_file = missing.unit().get(importer);
    REQUIRE(missing_file != nullptr);
    REQUIRE(missing_file->status == CompUnitStatus::Failed);
    REQUIRE_FALSE(missing_file->diagnostics.empty());
    REQUIRE_FALSE(missing_file->diagnostics.front().notes().empty());
}

TEST_CASE("Compilation detects import cycles", "[support][compilation][imports]")
{
    Compilation compilation;
    (void)compilation.add_virtual_input(
        "cyc/x.cora", "import \"y.cora\";\nfn x() {}\n");
    (void)compilation.unit().add_virtual_file(
        "cyc/y.cora", "import \"x.cora\";\nfn y() {}\n");

    std::string error;
    REQUIRE_FALSE(compilation.compile(error));
    REQUIRE(error.find("cycle") != std::string::npos);
}

TEST_CASE("Compilation runs parse and lower jobs in parallel",
          "[support][compilation][parallel]")
{
    CompilationOptions options;
    options.jobs = 4;
    options.parallel = true;
    Compilation compilation(options);

    const auto first = compilation.add_virtual_input(
        "parallel/a.cora", "fn a() -> i32 { return 1; }\n");
    const auto second = compilation.add_virtual_input(
        "parallel/b.cora", "fn b() -> i32 { return 2; }\n");
    const auto third = compilation.add_virtual_input(
        "parallel/c.cora", "fn c() -> i32 { return 3; }\n");

    std::string error;
    REQUIRE(compilation.compile(error));
    for (const auto id : {first, second, third})
    {
        const CompUnit::File *file = compilation.unit().get(id);
        REQUIRE(file != nullptr);
        REQUIRE(file->status == CompUnitStatus::Verified);
    }
    REQUIRE(compilation.roots().size() == 3);
    REQUIRE_FALSE(compilation.diagnostics()->has_errors());
}

TEST_CASE("Compilation forwards non-incremental and color options",
          "[support][compilation][options]")
{
    CompilationOptions options;
    options.incremental = false;
    options.color = false;
    Compilation compilation(options);
    REQUIRE_FALSE(compilation.diagnostics()->options().color);

    const auto id = compilation.add_virtual_input(
        "options/main.cora", "fn main() -> i32 { return 1; }\n");
    std::string error;
    REQUIRE(compilation.compile(error));
    const std::uint64_t first_revision =
        compilation.unit().get(id)->revision;

    REQUIRE(compilation.compile(error));
    REQUIRE(compilation.unit().get(id)->revision > first_revision);
}

TEST_CASE("Module maps import spellings and explicit links",
          "[support][module]")
{
    REQUIRE(Module::import_to_path("std::io") == "std/io.cora");
    REQUIRE(Module::import_to_path("calc") == "calc.cora");
    REQUIRE(Module::import_to_path("") .empty());

    Module module("app");
    module.add_search_dir("lib");
    module.add_search_dir("lib");
    REQUIRE(module.search_dirs().size() == 1);

    const std::vector<std::string> candidates =
        module.import_candidates("std::io", "src");
    REQUIRE(candidates.size() == 2);
    REQUIRE(candidates.front() == "src/std/io.cora");
    REQUIRE(candidates.back() == "lib/std/io.cora");

    Module imported("std");
    REQUIRE(module.add_import("std::io", &imported));
    REQUIRE(module.find_import("std::io") == &imported);
    REQUIRE(module.find_import("missing") == nullptr);
}

TEST_CASE("Compilation links modules explicitly", "[support][compilation][modules]")
{
    Compilation compilation;
    Module &importer = compilation.add_module("app", true);
    Module &imported = compilation.add_module("util", false);
    REQUIRE(compilation.link_modules(importer, "util", imported));

    (void)compilation.add_virtual_input(
        imported, "linked/util.cora", "fn helper() -> i32 { return 1; }\n",
        false);
    const auto id = compilation.add_virtual_input(
        importer, "linked/main.cora", "import \"util\";\nfn main() {}\n");

    std::string error;
    REQUIRE(compilation.compile(error));
    REQUIRE(compilation.unit().get(id)->status == CompUnitStatus::Verified);
}
