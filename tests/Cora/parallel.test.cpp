/**
 * @file parallel.test.cpp
 * @brief Regression tests for the dynamic worker pool, parallel front end,
 *        deterministic unit ordering, and parallel Sema body analysis.
 */

#include <Cora/AIR/Printer.h>
#include <Cora/AIR/Verifier.h>
#include <Cora/Core/ThreadPool.h>
#include <Cora/Driver/Compilation.h>
#include <Cora/Sema/Sema.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief Unique temporary directory removed when the test ends.
class TempDir final {
   public:
    TempDir() {
        static std::atomic<std::uint64_t> counter{0};
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("cora-parallel-tests-" + std::to_string(stamp) + "-" +
                 std::to_string(counter.fetch_add(1)));
        std::error_code error;
        fs::create_directories(path_, error);
        REQUIRE_FALSE(error);
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(path_, error);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

   private:
    fs::path path_;
};

/// @brief Writes one UTF-8 source file, creating parent directories.
[[nodiscard]] bool writeSource(const fs::path& path, std::string_view text) {
    std::error_code error;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), error);
        if (error) {
            return false;
        }
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        return false;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return output.good();
}

/// @brief Snapshot of one compilation run.
struct RunResult final {
    bool front_ok = false;
    std::vector<cora::driver::FrontEndDiagnostic> front_diagnostics;
    std::vector<cora::sema::Diagnostic> diagnostics;
    std::vector<std::string> unit_paths;
    std::vector<std::string> air_problems;
    std::string air;
    std::size_t error_count = 0;
    bool sema_ok = false;
};

/// @brief Compiles root files with the requested worker count.
[[nodiscard]] RunResult compileFiles(const std::vector<std::string>& roots,
                                     std::size_t jobs) {
    cora::driver::CompilationOptions options;
    options.jobs = jobs;
    cora::driver::Compilation compilation(std::move(options));
    for (const std::string& root : roots) {
        (void)compilation.add_root_file(root);
    }

    RunResult result;
    result.front_ok = compilation.compile();
    result.front_diagnostics = compilation.frontEndDiagnostics();
    const cora::sema::Result& analysis = compilation.analysis();
    result.diagnostics = analysis.diagnostics;
    result.error_count = analysis.errorCount();
    result.sema_ok = analysis.ok();
    for (cora::driver::Unit* unit : compilation.orderedUnits()) {
        result.unit_paths.push_back(unit->path);
    }
    if (result.front_ok && result.sema_ok) {
        result.air_problems = cora::air::Verifier::verify(
            analysis.module, compilation.pool());
        std::ostringstream output;
        cora::air::Printer::print(analysis.module, compilation.pool(),
                                  output);
        result.air = output.str();
    }
    return result;
}

/// @brief Formats semantic diagnostics for order-sensitive comparison.
[[nodiscard]] std::vector<std::string> diagnosticKeys(
    const std::vector<cora::sema::Diagnostic>& diagnostics) {
    std::vector<std::string> keys;
    keys.reserve(diagnostics.size());
    for (const cora::sema::Diagnostic& diagnostic : diagnostics) {
        keys.push_back(
            std::to_string(diagnostic.module) + ":" +
            std::to_string(diagnostic.line) + ":" +
            std::to_string(diagnostic.column) + ":" +
            std::to_string(static_cast<unsigned>(diagnostic.id)) + ":" +
            std::to_string(static_cast<unsigned>(diagnostic.severity)) + ":" +
            diagnostic.message);
    }
    return keys;
}

/// @brief Formats front-end diagnostics for comparison.
[[nodiscard]] std::vector<std::string> frontKeys(
    const std::vector<cora::driver::FrontEndDiagnostic>& diagnostics) {
    std::vector<std::string> keys;
    keys.reserve(diagnostics.size());
    for (const cora::driver::FrontEndDiagnostic& diagnostic : diagnostics) {
        keys.push_back(diagnostic.path + ": " + diagnostic.message);
    }
    return keys;
}

}  // namespace

TEST_CASE("WorkerPool drains dynamically submitted tasks",
          "[parallel][workerpool]") {
    cora::core::WorkerPool pool(4);
    std::atomic<int> completed{0};

    std::function<void(int)> spawn = [&](int depth) {
        ++completed;
        if (depth > 0) {
            pool.submit([&spawn, depth] { spawn(depth - 1); });
        }
    };

    for (int root = 0; root < 8; ++root) {
        pool.submit([&spawn] { spawn(3); });
    }
    pool.wait_idle();

    REQUIRE(completed.load() == 8 * 4);
    REQUIRE_NOTHROW(pool.wait_idle());
}

TEST_CASE("WorkerPool captures task exceptions and remains reusable",
          "[parallel][workerpool]") {
    cora::core::WorkerPool pool(2);
    pool.submit([] { throw std::runtime_error("worker boom"); });

    try {
        pool.wait_idle();
        FAIL("wait_idle should rethrow the captured task exception");
    } catch (const std::runtime_error& error) {
        REQUIRE(std::string_view(error.what()) == "worker boom");
    }

    std::atomic<bool> ran{false};
    pool.submit([&ran] { ran.store(true); });
    REQUIRE_NOTHROW(pool.wait_idle());
    REQUIRE(ran.load());
}

TEST_CASE("parallel front end loads transitive imports deterministically",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "math.cora", R"(
pub func mul(a: u32, b: u32) -> u32 {
    return a * b;
}
)"));
    REQUIRE(writeSource(root / "calc.cora", R"(
import "math";

pub func add(a: u32, b: u32) -> u32 {
    return a + b;
}

pub func square(x: u32) -> u32 {
    return math::mul(x, x);
}
)"));
    REQUIRE(writeSource(root / "main.cora", R"(
import "calc";
import "calc::{square}";

pub func main() -> u32 {
    let a := calc::add(3, 2);
    let b := square(a);
    if (b != 25) {
        return 1;
    }
    return b;
}
)"));

    const std::string main_path = (root / "main.cora").generic_string();
    const RunResult serial = compileFiles({main_path}, 1);
    const RunResult parallel = compileFiles({main_path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.error_count == 0);
    REQUIRE(parallel.error_count == 0);
    REQUIRE(serial.unit_paths.size() == 3);
    REQUIRE(serial.unit_paths == parallel.unit_paths);
    REQUIRE(serial.air == parallel.air);
    REQUIRE(serial.air.find("func calc::add") != std::string::npos);
    REQUIRE(serial.air.find("func math::mul") != std::string::npos);
    REQUIRE(serial.air.find("@calc::square") != std::string::npos);
}

TEST_CASE("diamond imports are deduplicated in parallel",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "common.cora", R"(
pub func base() -> u32 {
    return 1;
}
)"));
    REQUIRE(writeSource(root / "left.cora", R"(
import "common";

pub func left() -> u32 {
    return common::base() + 1;
}
)"));
    REQUIRE(writeSource(root / "right.cora", R"(
import "common";

pub func right() -> u32 {
    return common::base() + 2;
}
)"));
    REQUIRE(writeSource(root / "main.cora", R"(
import "left";
import "right";

pub func main() -> u32 {
    return left::left() + right::right();
}
)"));

    const std::string main_path = (root / "main.cora").generic_string();
    const RunResult serial = compileFiles({main_path}, 1);
    const RunResult parallel = compileFiles({main_path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.unit_paths.size() == 4);
    REQUIRE(serial.unit_paths == parallel.unit_paths);
    REQUIRE(serial.air == parallel.air);
}

TEST_CASE("import cycles analyze without deadlock or duplicate units",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "cycle_a.cora", R"(
import "cycle_b";

pub func a() -> u32 {
    return cycle_b::b() + 1;
}
)"));
    REQUIRE(writeSource(root / "cycle_b.cora", R"(
import "cycle_a";

pub func b() -> u32 {
    return cycle_a::a() + 1;
}
)"));
    REQUIRE(writeSource(root / "main.cora", R"(
import "cycle_a";

pub func main() -> u32 {
    return cycle_a::a();
}
)"));

    const std::string main_path = (root / "main.cora").generic_string();
    const RunResult serial = compileFiles({main_path}, 1);
    const RunResult parallel = compileFiles({main_path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.unit_paths.size() == 3);
    REQUIRE(serial.unit_paths == parallel.unit_paths);
    REQUIRE(serial.air == parallel.air);
}

TEST_CASE("missing imports produce deterministic diagnostics",
          "[parallel][compilation][diagnostics]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "missing.cora", R"(
import "does_not_exist";

pub func main() -> u32 {
    return 0;
}
)"));

    const std::string main_path = (root / "missing.cora").generic_string();
    const RunResult serial = compileFiles({main_path}, 1);
    const RunResult parallel = compileFiles({main_path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE_FALSE(serial.sema_ok);
    REQUIRE_FALSE(parallel.sema_ok);
    REQUIRE(serial.error_count == 1);
    REQUIRE(parallel.error_count == 1);
    REQUIRE(diagnosticKeys(serial.diagnostics) ==
            diagnosticKeys(parallel.diagnostics));
    REQUIRE(serial.diagnostics.front().id ==
            cora::diag::DiagID::err_unresolved_import);
    REQUIRE(serial.diagnostics.front().message.find("does_not_exist") !=
            std::string::npos);
}

TEST_CASE("nested and root-qualified import paths resolve in parallel",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "pkg" / "util.cora", R"(
pub func value() -> u32 {
    return 7;
}
)"));
    REQUIRE(writeSource(root / "plain" / "util2.cora", R"(
pub func value() -> u32 {
    return 9;
}
)"));
    REQUIRE(writeSource(root / "main.cora", R"(
import "pkg::util";
import "::plain::util2";

pub func main() -> u32 {
    return util::value() + util2::value();
}
)"));

    const std::string main_path = (root / "main.cora").generic_string();
    const RunResult serial = compileFiles({main_path}, 1);
    const RunResult parallel = compileFiles({main_path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.unit_paths.size() == 3);
    REQUIRE(serial.unit_paths == parallel.unit_paths);
    REQUIRE(serial.air == parallel.air);
    REQUIRE(serial.air.find("@util::value") != std::string::npos);
    REQUIRE(serial.air.find("@util2::value") != std::string::npos);
}

TEST_CASE("preloaded explicit modules satisfy imports",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    const std::string calc_path = (root / "calc.cora").generic_string();
    const std::string main_path = (root / "main.cora").generic_string();

    cora::driver::CompilationOptions options;
    options.jobs = 4;
    cora::driver::Compilation compilation(options);
    REQUIRE(compilation.add_source_unit("calc", calc_path, R"(
pub func add(a: u32, b: u32) -> u32 {
    return a + b;
}
)") != static_cast<std::size_t>(-1));
    REQUIRE(compilation.add_root_source(main_path, R"(
import "calc::{add}";

pub func main() -> u32 {
    return add(1, 2);
}
)",
                                        "main") != static_cast<std::size_t>(-1));
    REQUIRE(compilation.compile());
    REQUIRE(compilation.analysis().ok());
    REQUIRE(compilation.orderedUnits().size() == 2);
    REQUIRE(cora::air::Verifier::verify(compilation.analysis().module,
                                       compilation.pool())
                .empty());
    std::ostringstream output;
    cora::air::Printer::print(compilation.analysis().module,
                              compilation.pool(), output);
    REQUIRE(output.str().find("@calc::add") != std::string::npos);
}

TEST_CASE("same-basename imported files stay attached to their importer",
          "[parallel][compilation]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "a" / "util.cora", R"(
pub func value() -> u32 {
    return 11;
}
)"));
    REQUIRE(writeSource(root / "b" / "util.cora", R"(
pub func value() -> u32 {
    return 22;
}
)"));
    REQUIRE(writeSource(root / "a" / "main_a.cora", R"(
import "util";

pub func main_a() -> u32 {
    return util::value();
}
)"));
    REQUIRE(writeSource(root / "b" / "main_b.cora", R"(
import "util";

pub func main_b() -> u32 {
    return util::value();
}
)"));

    const std::vector<std::string> roots{
        (root / "a" / "main_a.cora").generic_string(),
        (root / "b" / "main_b.cora").generic_string()};
    const RunResult serial = compileFiles(roots, 1);
    const RunResult parallel = compileFiles(roots, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.unit_paths.size() == 4);
    REQUIRE(serial.unit_paths == parallel.unit_paths);
    REQUIRE(serial.air == parallel.air);
}

TEST_CASE("parallel Sema builds bodies, globals, and comptime arrays",
          "[parallel][sema]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "bodies.cora", R"(
const base: u32 = 10;
let counter: u32 = 5;

func add(a: u32, b: u32) -> u32 {
    return a + b + base + counter;
}

func twice(x: u32) -> u32 {
    return add(x, x);
}

func size_a() -> u32 {
    return 2 + 3;
}

func size_b() -> u32 {
    return 1 + 1;
}

func use_a() -> u32 {
    let values: [u32; size_a()] = [1, 2, 3, 4, 5];
    return values[0] + values[4];
}

func use_b() -> u32 {
    let values: [u32; size_b()] = [7, 8];
    return values[0] + values[1];
}

pub func main() -> u32 {
    return twice(3) + use_a() + use_b();
}
)"));

    const std::string path = (root / "bodies.cora").generic_string();
    const RunResult serial = compileFiles({path}, 1);
    const RunResult parallel = compileFiles({path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE(serial.sema_ok);
    REQUIRE(parallel.sema_ok);
    REQUIRE(serial.error_count == 0);
    REQUIRE(parallel.error_count == 0);
    REQUIRE(serial.air_problems.empty());
    REQUIRE(parallel.air_problems.empty());
    REQUIRE(serial.air == parallel.air);
    REQUIRE(serial.air.find("global mut counter") != std::string::npos);
    REQUIRE(serial.air.find("[u32; 5]") != std::string::npos);
    REQUIRE(serial.air.find("[u32; 2]") != std::string::npos);
}

TEST_CASE("comptime body cycles report the same diagnostic serially and in "
          "parallel",
          "[parallel][sema][diagnostics]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "comptime_cycle.cora", R"(
func length_a() -> u32 {
    let values: [u32; length_b()] = [1, 2];
    return values[0];
}

func length_b() -> u32 {
    let values: [u32; length_a()] = [3, 4];
    return values[0];
}

pub func main() -> u32 {
    return length_a();
}
)"));

    const std::string path = (root / "comptime_cycle.cora").generic_string();
    const RunResult serial = compileFiles({path}, 1);
    const RunResult parallel = compileFiles({path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE_FALSE(serial.sema_ok);
    REQUIRE_FALSE(parallel.sema_ok);
    REQUIRE(serial.error_count == 1);
    REQUIRE(parallel.error_count == 1);
    REQUIRE(diagnosticKeys(serial.diagnostics) ==
            diagnosticKeys(parallel.diagnostics));
    REQUIRE(serial.diagnostics.front().id ==
            cora::diag::DiagID::err_dependency_loop);
    REQUIRE(serial.diagnostics.front().message.find("length_a") !=
            std::string::npos);
}

TEST_CASE("parallel body diagnostics are merged deterministically",
          "[parallel][sema][diagnostics]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "body_errors.cora", R"(
func bad_one() -> u32 {
    return missing_a;
}

func bad_two() -> u32 {
    return missing_b;
}

func good() -> u32 {
    return 1;
}

pub func main() -> u32 {
    return good();
}
)"));

    const std::string path = (root / "body_errors.cora").generic_string();
    const RunResult serial = compileFiles({path}, 1);
    const RunResult parallel = compileFiles({path}, 4);

    REQUIRE(serial.front_ok);
    REQUIRE(parallel.front_ok);
    REQUIRE_FALSE(serial.sema_ok);
    REQUIRE_FALSE(parallel.sema_ok);
    REQUIRE(serial.error_count == 2);
    REQUIRE(parallel.error_count == 2);
    REQUIRE(diagnosticKeys(serial.diagnostics) ==
            diagnosticKeys(parallel.diagnostics));
    REQUIRE(serial.diagnostics[0].message.find("missing_a") !=
            std::string::npos);
    REQUIRE(serial.diagnostics[1].message.find("missing_b") !=
            std::string::npos);
}

TEST_CASE("front-end parse errors preserve deterministic root order",
          "[parallel][compilation][diagnostics]") {
    TempDir directory;
    const fs::path root = directory.path();
    REQUIRE(writeSource(root / "bad_one.cora", "func one( {\n"));
    REQUIRE(writeSource(root / "bad_two.cora", "func two( {\n"));

    const std::vector<std::string> roots{
        (root / "bad_two.cora").generic_string(),
        (root / "bad_one.cora").generic_string()};
    const RunResult serial = compileFiles(roots, 1);
    const RunResult parallel = compileFiles(roots, 4);

    REQUIRE_FALSE(serial.front_ok);
    REQUIRE_FALSE(parallel.front_ok);
    REQUIRE(serial.front_diagnostics.size() == 2);
    REQUIRE(parallel.front_diagnostics.size() == 2);
    REQUIRE(frontKeys(serial.front_diagnostics) ==
            frontKeys(parallel.front_diagnostics));
    REQUIRE(serial.front_diagnostics[0].path.find("bad_two.cora") !=
            std::string::npos);
    REQUIRE(serial.front_diagnostics[1].path.find("bad_one.cora") !=
            std::string::npos);
}
