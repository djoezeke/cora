#include <cora/fmt/Fmt.h>
#include <mytoml/mytoml.hpp>
#include <cora/Support/SourceManager.h>
#include <cora/Support/DiagnosticEngine.h>
#include <fstream>

using namespace cora;
using namespace mytoml;

int main(int argc, char **argv)
{

  auto options = cora::fmt::ParseCommandLineOptions(argc, argv);
auto files = options->get<std::vector<std::string>>("files");

    cora::SourceManager source_manager;
    cora::diag::DiagnosticEngine diag_engine;

  if (!files.empty()) {

    for (const auto &file : files) {
        std::ifstream input(file, std::ios::binary);
        if (!input) {
            diag_engine.reportError("cannot read file: " + file);
            return 1;
        }

        std::string content((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
        source_manager.add_virtual_file(file, content);
    }

} else {

  }

  for (const auto &file : files) {
    auto file_id = source_manager.get_file_id(file);
    if (!file_id) {
        diag_engine.reportError("file not found in source manager: " + file);
        continue;
    }

    auto source = source_manager.get_source(*file_id);
    if (!source) {
        diag_engine.reportError("failed to get source for file: " + file);
        continue;
    }

    std::string formatted_source = cora::fmt::format_source(*source);

    if (options->get<bool>("check")) {
        auto error = cora::fmt::check(file, diag_engine);

        return error ? 1 : 0;
    } 
    
    auto error = cora::fmt::format(file,diag_engine);
    return error ? 1 : 0;

  }
}
