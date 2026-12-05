#include <Cora/Driver/Driver.h>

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
    REQUIRE(c_content.str().find("int32_t add(int32_t a, int32_t b)") !=
            std::string::npos);

    std::ifstream ll_file(llvm_ir, std::ios::binary);
    std::ostringstream ll_content;
    ll_content << ll_file.rdbuf();
    REQUIRE(ll_content.str().find("define i32 @main()") != std::string::npos);
    REQUIRE(ll_content.str().find("call i32 @add(i32 3, i32 2)") !=
            std::string::npos);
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
