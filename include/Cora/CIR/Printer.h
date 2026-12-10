/**
 * @file Printer.h
 * @brief Declares the human-readable CIR text printer.
 */
#ifndef CORA_CIR_PRINTER_H
#define CORA_CIR_PRINTER_H

#include <Cora/CIR/CIR.h>

#include <ostream>

namespace cora::cir
{

    /**
     * @brief Renders CIR instructions and metadata as indented text.
     *
     * The printer is stateless and never mutates the representation. Output
     * includes instruction indices, opcode names, decoded operands, resolved
     * source locations, and function/block nesting.
     */
    class Printer
    {
    public:
        /**
         * @brief Writes a textual dump of `cir` to `os`.
         *
         * @param[in] cir Representation to render.
         * @param[in,out] os Destination stream.
         */
        static void print(const CIR &cir, std::ostream &os);
    };

} // namespace cora::cir

#endif // CORA_CIR_PRINTER_H
