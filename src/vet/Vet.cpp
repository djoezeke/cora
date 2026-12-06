#include <Cora/Driver/Driver.h>
#include <cora/vet/Vet.h>

namespace cora::tooling::vet
{
    int run(int argc, const char *const *argv, std::ostream &out,
            std::ostream &err)
    {
        return driver::Driver{}.run_tool("vet", argc, argv, out, err);
    }
} // namespace cora::tooling::vet
