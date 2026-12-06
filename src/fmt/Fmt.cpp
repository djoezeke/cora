#include <Cora/Driver/Driver.h>
#include <cora/fmt/Fmt.h>

namespace cora::tooling::fmt
{
    int run(int argc, const char *const *argv, std::ostream &out,
            std::ostream &err)
    {
        return driver::Driver{}.run_tool("fmt", argc, argv, out, err);
    }
} // namespace cora::tooling::fmt
