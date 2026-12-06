#include <Cora/Driver/Driver.h>
#include <cora/fmt/Fmt.h>
#include <cora/vet/Vet.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    [[nodiscard]] fs::path unique_directory()
    {
        const auto stamp = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();
        fs::path path = fs::temp_directory_path() /
                        ("cora-driver-" + std::to_string(stamp));
        std::error_code code;
        fs::create_directories(path, code);
        return path;
    }

    void writeFile(const fs::path &path, const std::string &content)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        REQUIRE(file);
        file << content;
    }

    struct TemporaryProject final
    {
        fs::path root = unique_directory();

        TemporaryProject()
        {
            writeFile(root / "cora.toml",
                      "[project]\n"
                      "name = \"driver-test\"\n"
                      "version = \"0.1.0\"\n");
            writeFile(root / "src" / "main.cora", R"(
import "calc";

pub func main() -> u32 {
    let a := add(3, 2);
    if (a != 5) {
        return 1;
    }
    return 0;
}
)");
            writeFile(root / "src" / "calc.cora", R"(
pub func add(a: u32, b: u32) -> u32 {
    return a + b;
}
)");
        }

        ~TemporaryProject()
        {
            std::error_code code;
            fs::remove_all(root, code);
        }

        TemporaryProject(const TemporaryProject &) = delete;
        TemporaryProject &operator=(const TemporaryProject &) = delete;
    };

    [[nodiscard]] int runDriver(const std::vector<std::string> &arguments,
                                std::ostream &out, std::ostream &err)
    {
        std::vector<const char *> argv;
        argv.push_back("cora");
        for (const std::string &argument : arguments)
            argv.push_back(argument.c_str());
        return cora::driver::Driver{}.run(static_cast<int>(argv.size()),
                                          argv.data(), out, err);
    }

    [[nodiscard]] int runFmt(const std::vector<std::string> &arguments,
                             std::ostream &out, std::ostream &err)
    {
        std::vector<const char *> argv{"cora-fmt"};
        for (const std::string &argument : arguments)
            argv.push_back(argument.c_str());
        return cora::tooling::fmt::run(static_cast<int>(argv.size()),
                                       argv.data(), out, err);
    }

    [[nodiscard]] int runVet(const std::vector<std::string> &arguments,
                             std::ostream &out, std::ostream &err)
    {
        std::vector<const char *> argv{"cora-vet"};
        for (const std::string &argument : arguments)
            argv.push_back(argument.c_str());
        return cora::tooling::vet::run(static_cast<int>(argv.size()),
                                       argv.data(), out, err);
    }
} // namespace

TEST_CASE("driver builds a project and emits C and LLVM IR",
          "[driver][integration]")
{
    TemporaryProject project;
    std::ostringstream out;
    std::ostringstream err;

    const int result = runDriver(
        {"--emit", "c", "--emit", "llvm-ir", project.root.string()}, out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);
    REQUIRE(err.str().empty());

    const fs::path c_source = project.root / "src" / "main.c";
    const fs::path llvm_ir = project.root / "src" / "main.ll";
    REQUIRE(fs::is_regular_file(c_source));
    REQUIRE(fs::is_regular_file(llvm_ir));

    std::ifstream c_file(c_source, std::ios::binary);
    std::ostringstream c_content;
    c_content << c_file.rdbuf();
    REQUIRE(c_content.str().find("int main(void)") != std::string::npos);
    REQUIRE(c_content.str().find("uint32_t add(uint32_t a, uint32_t b)") !=
            std::string::npos);
    REQUIRE(c_content.str().find("#line ") != std::string::npos);
    REQUIRE(c_content.str().find("main.cora") != std::string::npos);

    std::ifstream ll_file(llvm_ir, std::ios::binary);
    std::ostringstream ll_content;
    ll_content << ll_file.rdbuf();
    REQUIRE(ll_content.str().find("define i32 @main()") != std::string::npos);
    REQUIRE(ll_content.str().find("call i32 @add(i32 3, i32 2)") !=
            std::string::npos);
    REQUIRE(fs::is_directory(project.root / ".cora-cache" / "c"));

    std::ostringstream cached_out;
    std::ostringstream cached_err;
    const int cached_result = runDriver(
        {"--verbose", "--emit", "cir", project.root.string()},
        cached_out, cached_err);
    INFO("cached stderr: " << cached_err.str());
    REQUIRE(cached_result == 0);
    REQUIRE(cached_err.str().empty());
    REQUIRE(cached_out.str().find("CIR cache hit:") != std::string::npos);

    fs::path cache_path;
    for (const fs::directory_entry &entry :
         fs::recursive_directory_iterator(project.root / ".cora-cache" / "c"))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".cir")
        {
            cache_path = entry.path();
            break;
        }
    }
    REQUIRE_FALSE(cache_path.empty());
    writeFile(cache_path, "invalid CIR cache");

    std::ostringstream regenerated_out;
    std::ostringstream regenerated_err;
    const int regenerated_result = runDriver(
        {"--verbose", "--emit", "cir", project.root.string()},
        regenerated_out, regenerated_err);
    INFO("regeneration stderr: " << regenerated_err.str());
    REQUIRE(regenerated_result == 0);
    REQUIRE(regenerated_out.str().find("CIR cache miss:") !=
            std::string::npos);

    std::ostringstream verified_out;
    std::ostringstream verified_err;
    const int verified_result = runDriver(
        {"--verbose", "--emit", "cir", project.root.string()},
        verified_out, verified_err);
    INFO("verified cache stderr: " << verified_err.str());
    REQUIRE(verified_result == 0);
    REQUIRE(verified_out.str().find("CIR cache hit:") !=
            std::string::npos);
}

TEST_CASE("driver does not generate CIR cache for parse errors",
          "[driver][cache]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora",
              "pub func main( -> u32 { return 0; }\n");

    std::ostringstream out;
    std::ostringstream err;
    const int result =
        runDriver({"--emit", "cir", project.root.string()}, out, err);
    REQUIRE(result != 0);
    REQUIRE(err.str().find("main.cora:") != std::string::npos);
    REQUIRE(err.str().find("expected") != std::string::npos);
    REQUIRE(err.str().find('^') != std::string::npos);
    REQUIRE_FALSE(fs::exists(project.root / ".cora-cache" / "c"));
}

TEST_CASE("fmt and vet render syntax diagnostics with source locations",
          "[driver][diagnostics]")
{
    TemporaryProject project;
    const fs::path source = project.root / "src" / "main.cora";
    writeFile(source, "pub func main( -> u32 { return 0; }\n");

    std::ostringstream fmt_out;
    std::ostringstream fmt_err;
    REQUIRE(runFmt({source.string()}, fmt_out, fmt_err) != 0);
    REQUIRE(fmt_err.str().find("main.cora:") != std::string::npos);
    REQUIRE(fmt_err.str().find("expected") != std::string::npos);
    REQUIRE(fmt_err.str().find('^') != std::string::npos);

    std::ostringstream vet_out;
    std::ostringstream vet_err;
    REQUIRE(runVet({"--no-cache", "--no-manifest", source.string()},
                   vet_out, vet_err) != 0);
}

TEST_CASE("driver can disable its compiler cache", "[driver][cache]")
{
    TemporaryProject project;
    std::ostringstream out;
    std::ostringstream err;

    const int result = runDriver(
        {"--no-cache", "--emit", "cir", project.root.string()}, out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);
    REQUIRE_FALSE(fs::exists(project.root / ".cora-cache"));
}

TEST_CASE("driver can relocate its compiler cache", "[driver][cache]")
{
    TemporaryProject project;
    const fs::path cache_dir = project.root / "shared-cache";
    std::ostringstream out;
    std::ostringstream err;

    const int result = runDriver(
        {"--cache-dir", cache_dir.string(), "--emit", "cir",
         project.root.string()},
        out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);
    REQUIRE(fs::is_directory(cache_dir / "c"));
    REQUIRE_FALSE(fs::exists(project.root / ".cora-cache"));
}

TEST_CASE("driver emits a companion C header on request",
          "[driver][integration][header]")
{
    TemporaryProject project;
    std::ostringstream out;
    std::ostringstream err;

    const int result = runDriver(
        {"--emit-header", project.root.string()}, out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);
    REQUIRE(err.str().empty());

    const fs::path header_path = project.root / "src" / "main.h";
    REQUIRE(fs::is_regular_file(header_path));
    std::ifstream header_file(header_path, std::ios::binary);
    std::ostringstream header_content;
    header_content << header_file.rdbuf();
    REQUIRE(header_content.str().find("int main(void);") != std::string::npos);
    REQUIRE(header_content.str().find(
                "uint32_t add(uint32_t a, uint32_t b);") !=
            std::string::npos);
    REQUIRE(header_content.str().find("extern \"C\"") != std::string::npos);
}

TEST_CASE("driver resolves Cora libraries and declares hosted externs",
          "[driver][integration][library]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora", R"(
import "corelib/core";
import "std/io";
import "std/file";

pub func main() -> u32 {
    let status := println("library test");
    if (is_ok(status)) {
        return min_u32(0, 1);
    }
    return 1;
}
)");
    writeFile(project.root / "lib" / "corelib" / "core.cora", R"(
pub func min_u32(left: u32, right: u32) -> u32 {
    if (left < right) { return left; }
    return right;
}
pub func is_ok(status: i32) -> bool { return status >= 0; }
)");
    writeFile(project.root / "lib" / "std" / "io.cora", R"(
import "corelib/core";
extern func puts(message: string) -> i32;
extern func getchar() -> i32;
extern func putchar(character: i32) -> i32;
pub func println(message: string) -> i32 { return puts(message); }
pub func read_console_byte() -> i32 { return getchar(); }
pub func write_console_byte(character: i32) -> i32 {
    return putchar(character);
}
)");
    writeFile(project.root / "lib" / "std" / "file.cora", R"(
extern func fopen(path: string, mode: string) -> *u8;
extern func fclose(file: *u8) -> i32;
pub func open_read(path: string) -> *u8 { return fopen(path, "rb"); }
pub func close(file: *u8) -> i32 { return fclose(file); }
)");

    std::ostringstream out;
    std::ostringstream err;
    const int result = runDriver(
        {"--emit", "c", "--emit", "llvm-ir", "--emit-header",
         project.root.string()},
        out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);

    std::ifstream c_file(project.root / "src" / "main.c", std::ios::binary);
    std::ostringstream c_content;
    c_content << c_file.rdbuf();
    REQUIRE(c_content.str().find("int32_t puts(const char * message);") !=
            std::string::npos);
    REQUIRE(c_content.str().find("fopen(") != std::string::npos);

    std::ifstream ll_file(project.root / "src" / "main.ll", std::ios::binary);
    std::ostringstream ll_content;
    ll_content << ll_file.rdbuf();
    REQUIRE(ll_content.str().find("declare i32 @puts(ptr)") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("declare i32 @getchar()") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("declare i32 @putchar(i32)") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("declare ptr @fopen(ptr, ptr)") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("call i32 @puts(ptr") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("define i32 @puts") == std::string::npos);

    std::ifstream header_file(project.root / "src" / "main.h",
                              std::ios::binary);
    std::ostringstream header_content;
    header_content << header_file.rdbuf();
    REQUIRE(header_content.str().find("println(") != std::string::npos);
    REQUIRE(header_content.str().find("open_read(") != std::string::npos);
    REQUIRE(header_content.str().find("puts(") == std::string::npos);
    REQUIRE(header_content.str().find("fopen(") == std::string::npos);
}

TEST_CASE("core library compiles without hosted modules",
          "[driver][integration][library]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora", R"(
import "corelib/core";
pub func main() -> u32 { return min_u32(3, 5); }
)");
    writeFile(project.root / "lib" / "corelib" / "core.cora", R"(
pub func min_u32(left: u32, right: u32) -> u32 {
    if (left < right) { return left; }
    return right;
}
)");

    std::ostringstream out;
    std::ostringstream err;
    const int result = runDriver(
        {"--emit", "c", "--emit", "llvm-ir", project.root.string()}, out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);

    std::ifstream ll_file(project.root / "src" / "main.ll", std::ios::binary);
    std::ostringstream ll_content;
    ll_content << ll_file.rdbuf();
    REQUIRE(ll_content.str().find("define i32 @min_u32") !=
            std::string::npos);
    REQUIRE(ll_content.str().find("declare ") == std::string::npos);
}

TEST_CASE("driver check reports unresolved names and writes no artifacts",
          "[driver][integration]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora", R"(
pub func main() -> u32 {
    return missing(1);
}
)");

    std::ostringstream out;
    std::ostringstream err;
    const int result =
        runDriver({"check", project.root.string()}, out, err);
    REQUIRE(result == 1);
    REQUIRE(err.str().find("missing") != std::string::npos);
    REQUIRE_FALSE(fs::exists(project.root / "src" / "main.c"));
    REQUIRE_FALSE(fs::exists(project.root / "src" / "main.ll"));
}

TEST_CASE("driver resolves selected imports and emits both backends",
          "[driver][integration][import]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora", R"(
import "calc::{add}";
pub func main() -> u32 { return add(2, 3); }
)");
    std::ostringstream out;
    std::ostringstream err;
    const int result = runDriver(
        {"--emit", "c", "--emit", "llvm-ir", project.root.string()}, out, err);
    INFO("stderr: " << err.str());
    REQUIRE(result == 0);
    REQUIRE(fs::is_regular_file(project.root / "src" / "main.c"));
    REQUIRE(fs::is_regular_file(project.root / "src" / "main.ll"));
}

TEST_CASE("driver rejects selected names absent from the imported modules",
          "[driver][integration][import]")
{
    TemporaryProject project;
    writeFile(project.root / "src" / "main.cora", R"(
import "calc::{missing}";
pub func main() -> u32 { return 0; }
)");
    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(runDriver({"check", project.root.string()}, out, err) == 1);
    REQUIRE(err.str().find("unresolved imported name 'missing'") !=
            std::string::npos);
}

TEST_CASE("formatter and vet commands read their dedicated config files",
          "[driver][tools]")
{
    TemporaryProject project;
    const fs::path source = project.root / "src" / "main.cora";
    writeFile(source, "pub func main() -> u32 {\nreturn 0;\n}\n");
    writeFile(project.root / "corafmt.toml",
              "indent_width = 2\nuse_tabs = false\n");

    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(runFmt({"--check", source.string()}, out, err) == 1);
    REQUIRE(err.str().find("needs formatting") != std::string::npos);
    REQUIRE(err.str().find("main.cora:1:1") != std::string::npos);
    REQUIRE(err.str().find("replace with formatted source") !=
            std::string::npos);
    err.str({});
    err.clear();
    REQUIRE(runFmt({source.string()}, out, err) == 0);
    std::ifstream formatted_file(source, std::ios::binary);
    std::ostringstream formatted;
    formatted << formatted_file.rdbuf();
    REQUIRE(formatted.str().find("  return 0;") != std::string::npos);

    writeFile(project.root / "coravet.toml", "verbose = true\n");
    err.str({});
    err.clear();
    REQUIRE(runVet({source.string()}, out, err) == 0);
    REQUIRE(fs::is_directory(project.root / ".cora-cache" / "vet"));
    out.str({});
    out.clear();
    REQUIRE(runVet({source.string()}, out, err) == 0);

    std::error_code remove_error;
    fs::remove(project.root / "corafmt.toml", remove_error);
    writeFile(project.root / "cora.toml",
              "[project]\nname = \"formatter-config-test\"\n"
              "[tool.fmt]\nindent_width = 3\n");
    writeFile(source, "pub func main() -> u32 {\nreturn 0;\n}\n");
    err.str({});
    err.clear();
    REQUIRE(runFmt({source.string()}, out, err) == 0);
    std::ifstream project_formatted_file(source, std::ios::binary);
    std::ostringstream project_formatted;
    project_formatted << project_formatted_file.rdbuf();
    REQUIRE(project_formatted.str().find("   return 0;") != std::string::npos);
}

TEST_CASE("standalone tools resolve imports and format root-level main.cora",
          "[driver][tools][import]")
{
    TemporaryProject project;
    const fs::path root = project.root;
    std::error_code remove_error;
    fs::remove(root / "cora.toml", remove_error);
    writeFile(root / "main.cora",
              "import \"stdlib::io::println\";\n\n"
              "pub\nfunc\nmain()\n-> u32 {\n"
              "    println(\"Hello from Cora std!\");\n"
              "    return 0;\n}\n");
    writeFile(root / "lib" / "stdlib" / "io.cora",
              "extern func puts(message: string) -> i32;\n"
              "pub func println(message: string) -> i32 {\n"
              "return puts(message);\n}\n");

    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(runVet({"--no-manifest", "--no-cache",
                    (root / "main.cora").string()},
                   out, err) == 0);
    REQUIRE(err.str().empty());

    out.str({});
    out.clear();
    REQUIRE(runFmt({"--stdout", (root / "main.cora").string()}, out, err) ==
            0);
    REQUIRE(out.str().find("pub func main() -> u32 {") != std::string::npos);
    REQUIRE(out.str().find("    println(") != std::string::npos);
}

TEST_CASE("cora dispatches fmt and vet to sibling standalone tools",
          "[driver][tools][dispatch]")
{
    TemporaryProject project;
    const fs::path source = project.root / "src" / "main.cora";
    writeFile(source, "pub func main() -> u32 {\nreturn 0;\n}\n");

    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(runDriver({"fmt", source.string()}, out, err) == 0);

    std::ifstream formatted_file(source, std::ios::binary);
    std::ostringstream formatted;
    formatted << formatted_file.rdbuf();
    REQUIRE(formatted.str().find("    return 0;") != std::string::npos);
    REQUIRE(runDriver({"vet", "--no-cache", source.string()}, out, err) == 0);
}
