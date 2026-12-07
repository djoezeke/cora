#ifndef CORA_AST_PRINTER_H
#define CORA_AST_PRINTER_H

#include <Cora/AST/AST.h>

#include <ostream>

namespace cora::ast
{

class Printer {
public:
    static void print(const AST& ast, std::ostream& os);
};

} // namespace cora::ast

#endif // CORA_AST_PRINTER_H
