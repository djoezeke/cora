#ifndef CORA_VET_VET_H
#define CORA_VET_VET_H

#include <iosfwd>

namespace cora::tooling::vet
{
    int run(int argc, const char *const *argv, std::ostream &out,
            std::ostream &err);
} // namespace cora::tooling::vet

#endif // CORA_VET_VET_H
