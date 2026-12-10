/**
 * @file Reader.h
 * @brief Declares owning and borrowed deserialization for CIR disk images.
 */
#ifndef CORA_CIR_READER_H
#define CORA_CIR_READER_H

#include <Cora/CIR/CIR.h>

#include <istream>

namespace cora::cir
{
    /**
     * @brief Reads serialized CIR images produced by `Writer`.
     *
     * `read` copies every section into an owning `CIR`; `view` validates the
     * image and exposes it without copying. Both entry points reject
     * truncated, oversized, or structurally invalid images.
     */
    class Reader
    {
    public:
        /**
         * @brief Reads a complete image from `is` into `cir`.
         *
         * On failure `cir` is left unchanged and an exception is thrown.
         *
         * @param[out] cir Destination representation; existing contents are
         *        replaced on success.
         * @param[in,out] is Stream positioned at the start of a CIR image.
         * @throws std::runtime_error When the stream is truncated, malformed,
         *         oversized, or fails verification.
         */
        static void read(CIR &cir, std::istream &is);
        /**
         * @brief Validates a serialized image and returns a borrowed view.
         *
         * @param[in] bytes Complete serialized image; must outlive the view.
         * @return Borrowed view, or `std::nullopt` when the image is invalid.
         */
        static std::optional<CIRView>
        view(std::span<const std::byte> bytes) noexcept
        {
            return CIRView::open(bytes);
        }
    };

} // namespace cora::cir

#endif // CORA_CIR_READER_H
