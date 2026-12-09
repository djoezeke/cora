#ifndef CORA_DRIVER_DRIVER_H
#define CORA_DRIVER_DRIVER_H

#include <iosfwd>
#include <string>
#include <string_view>

namespace cora::ast
{
    struct AST;
}

namespace cora::cir
{
    class CIR;
}

namespace cora::driver
{
    class Driver
    {
    public:
        [[nodiscard]] static bool lower_source(std::string_view source,
                                               ast::AST &ast, cir::CIR &cir,
                                               std::string &error,
                                               std::string_view source_name = {});

        int run(int argc, char **argv, std::ostream &out,
                std::ostream &err) const;
    };

} // namespace cora::driver

#endif // CORA_DRIVER_DRIVER_H
