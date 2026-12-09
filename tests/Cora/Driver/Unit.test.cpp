#include <Cora/Driver/Unit.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/SourceManager.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

using cora::core::FileID;
using cora::core::INVALID_FILE_ID;
using cora::driver::Unit;
using cora::driver::UnitStatus;

namespace
{
    struct UnitFixture
    {
        std::shared_ptr<cora::core::SourceManager> sources =
            std::make_shared<cora::core::SourceManager>();
        std::shared_ptr<cora::support::InternPool> pool =
            std::make_shared<cora::support::InternPool>();
        Unit unit{sources, pool};
    };
} // namespace

TEST_CASE("Unit compiles a virtual file through every phase",
          "[driver][unit]")
{
    UnitFixture fixture;
    const FileID id = fixture.unit.add_virtual_file(
        "proj/main.cora", "fn main() -> i32 { return 7; }\n", true);
    REQUIRE(id != INVALID_FILE_ID);
    REQUIRE(fixture.unit.size() == 1);
    REQUIRE(fixture.unit.roots() == std::vector<FileID>{id});

    std::string error;
    REQUIRE(fixture.unit.compile_file(id, error));
    REQUIRE(error.empty());

    const cora::driver::FileState *state = fixture.unit.get(id);
    REQUIRE(state != nullptr);
    REQUIRE(state->status == UnitStatus::Verified);
    REQUIRE(state->has_tree());
    REQUIRE(state->has_cir());
    REQUIRE_FALSE(state->failed());
    REQUIRE_FALSE(state->cir.empty());
    REQUIRE(state->cir.source_file_id == id);
    REQUIRE(state->path == "proj/main.cora");
    REQUIRE(fixture.unit.all_ok());

    const std::uint64_t revision = state->revision;
    REQUIRE(fixture.unit.compile_file(id, error));
    REQUIRE(fixture.unit.get(id)->revision == revision);
}

TEST_CASE("Unit resolves imports, orders files, and invalidates dependents",
          "[driver][unit][imports]")
{
    UnitFixture fixture;
    const FileID a = fixture.unit.add_virtual_file(
        "proj/a.cora",
        "import \"b.cora\";\nfn a() -> i32 { return b(); }\n", true);
    const FileID b = fixture.unit.add_virtual_file(
        "proj/b.cora", "fn b() -> i32 { return 2; }\n", false);
    REQUIRE(a != INVALID_FILE_ID);
    REQUIRE(b != INVALID_FILE_ID);

    std::string error;
    REQUIRE(fixture.unit.parse_file(a, error));
    const std::vector<FileID> imports = fixture.unit.resolve_imports(a, error);
    REQUIRE(error.empty());
    REQUIRE(imports == std::vector<FileID>{b});
    REQUIRE(fixture.unit.get(a)->imports == std::vector<FileID>{b});

    REQUIRE(fixture.unit.compile_file(b, error));
    REQUIRE(fixture.unit.compile_file(a, error));
    REQUIRE(fixture.unit.get(a)->status == UnitStatus::Verified);
    REQUIRE(fixture.unit.all_ok());

    const std::vector<FileID> order = fixture.unit.topological_order({a});
    REQUIRE(order.size() == 2);
    REQUIRE(order.front() == b);
    REQUIRE(order.back() == a);

    fixture.unit.invalidate(b);
    REQUIRE(fixture.unit.get(b)->dirty);
    REQUIRE(fixture.unit.get(a)->dirty);
    REQUIRE(fixture.unit.get(b)->status == UnitStatus::Loaded);
    REQUIRE(fixture.unit.get(a)->status == UnitStatus::Parsed);

    REQUIRE(fixture.unit.compile_file(a, error));
    REQUIRE(fixture.unit.get(a)->status == UnitStatus::Verified);
}

TEST_CASE("Unit detects import cycles", "[driver][unit][imports]")
{
    UnitFixture fixture;
    const FileID x = fixture.unit.add_virtual_file(
        "cyc/x.cora", "import \"y.cora\";\nfn x() {}\n", true);
    const FileID y = fixture.unit.add_virtual_file(
        "cyc/y.cora", "import \"x.cora\";\nfn y() {}\n", false);

    std::string error;
    REQUIRE(fixture.unit.parse_file(x, error));
    REQUIRE(fixture.unit.parse_file(y, error));
    (void)fixture.unit.resolve_imports(x, error);
    (void)fixture.unit.resolve_imports(y, error);

    std::vector<FileID> cycle;
    REQUIRE(fixture.unit.has_cycle(&cycle));
    REQUIRE(cycle.size() >= 2);
    REQUIRE(cycle.front() == cycle.back());
}

TEST_CASE("Unit records parse failures and reports not-all-ok",
          "[driver][unit][errors]")
{
    UnitFixture fixture;
    const FileID bad = fixture.unit.add_virtual_file(
        "bad.cora", "fn main( {\n", true);
    REQUIRE(bad != INVALID_FILE_ID);

    std::string error;
    REQUIRE_FALSE(fixture.unit.compile_file(bad, error));
    REQUIRE_FALSE(error.empty());
    REQUIRE(fixture.unit.get(bad)->failed());
    REQUIRE_FALSE(fixture.unit.all_ok());
    REQUIRE_FALSE(fixture.unit.get(bad)->cir.size() != 0);
}
