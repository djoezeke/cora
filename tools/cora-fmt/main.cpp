#include <cora/fmt/Fmt.h>
#include <mytoml/mytoml.hpp>

using namespace cora;
using namespace mytoml;

int main(int argc, char **argv)
{

  auto options =cora::fmt::ParseCommandLineOptions(argc, argv);
    
  if (!Files.empty()) {
    std::ifstream ExternalFileOfFiles{std::string(Files)};
    std::string Line;
    unsigned LineNo = 1;
    while (std::getline(ExternalFileOfFiles, Line)) {
      FileNames.push_back(Line);
      LineNo++;
    }
    errs() << "Clang-formatting " << LineNo << " files\n";
  }

  if (FileNames.empty()) {
    if (isIgnored(AssumeFileName)) {
      // The user should be able to expect that running
      // `cat foo | clang-format --assume-filename foo` and writing the output
      // to foo will format foo.
      // Thus, we need to just output stdin untouched if it is ignored.
      if (!OutputXML)
        outs() << MemoryBuffer::getSTDIN()->get()->getBuffer();
      return 0;
    }
    return clang::format::format("-", FailOnIncompleteFormat);
  }

  if (FileNames.size() > 1 &&
      (!Offsets.empty() || !Lengths.empty() || !LineRanges.empty())) {
    errs() << "error: -offset, -length and -lines can only be used for "
              "single file.\n";
    return 1;
  }

  unsigned FileNo = 1;
  bool Error = false;
  for (const auto &FileName : FileNames) {
    const bool Ignored = isIgnored(FileName);
    if (ListIgnored) {
      if (Ignored)
        outs() << FileName << '\n';
      continue;
    }
    if (Ignored)
      continue;
    if (Verbose) {
      errs() << "Formatting [" << FileNo++ << "/" << FileNames.size() << "] "
             << FileName << "\n";
    }
    Error |= clang::format::format(FileName, FailOnIncompleteFormat);
  }
  return Error ? 1 : 0;
}
