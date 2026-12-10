/**
 * @file Writer.h
 * @brief Declares serialization of CIR into the versioned disk format.
 */
#ifndef CORA_CIR_WRITER_H
#define CORA_CIR_WRITER_H

#include <Cora/CIR/CIR.h>

#include <ostream>

namespace cora::cir
{
    /**
     * @brief Serializes verified CIR into the little-endian disk format.
     *
     * The writer emits a fixed header, packed instruction records, extra
     * payload words, the string pool, per-instruction source records, and a
     * typed/CFG metadata section. The image is self-contained and can be
     * memory-mapped for allocation-free reads through `CIRView`.
     */
    class Writer
    {
    public:
        /**
         * @brief Writes `cir` to `os`.
         *
         * @param[in] cir Representation to serialize; must satisfy
         *        `invariants_hold()` and pass `Verifier`.
         * @param[in,out] os Destination stream.
         * @throws std::runtime_error When the host is not little-endian, the
         *         CIR is invalid or oversized, verification fails, or the
         *         stream cannot accept the image.
         */
        static void write(const CIR &cir, std::ostream &os);
    };

} // namespace cora::cir

#endif // CORA_CIR_WRITER_H
