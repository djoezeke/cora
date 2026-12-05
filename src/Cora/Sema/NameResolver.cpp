#include <Cora/Sema/NameResolver.h>

namespace cora::sema
{
    bool NameResolver::resolve(const cir::CIR &module, SymbolTable &symbols,
                               std::vector<std::string> &errors) const
    {
        bool ok = true;
        for (const cir::Body &body : module.bodies)
        {
            if (body.name.empty())
                continue;
            const Symbol::Kind kind =
                body.is_function ? Symbol::Kind::Function : Symbol::Kind::Type;
            if (!symbols.declare({body.name, kind, 0, false, false}))
            {
                errors.push_back("duplicate declaration: " + body.name);
                ok = false;
            }
        }
        for (const cir::CIR::Import &import : module.imports)
        {
            for (const std::string &name : import.symbols)
            {
                if (symbols.lookup(name) == nullptr)
                {
                    errors.push_back("unresolved imported name '" + name +
                                     "' from '" + import.module + "'");
                    ok = false;
                }
            }
        }
        return ok;
    }
} // namespace cora::sema
