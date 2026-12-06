#ifndef CORA_FMT_FMT_H
#define CORA_FMT_FMT_H

#include <iosfwd>

namespace cora::tooling::fmt
{
    int run(int argc, const char *const *argv, std::ostream &out,
            std::ostream &err);
} // namespace cora::tooling::fmt

#endif // CORA_FMT_FMT_H
