/**
 * @file Passs.h
 * @brief Declares the CIR transformation-pass interface and pass manager.
 */
#ifndef CORA_CIR_PASS_H
#define CORA_CIR_PASS_H

#include <Cora/CIR/CIR.h>

#include <memory>

namespace cora::cir
{

    /**
     * @brief Interface for one in-place CIR transformation.
     *
     * Passes borrow the `CIR` supplied to `run`, may mutate it, and must report
     * whether the representation changed so the manager can iterate to a
     * fixpoint.
     */
    class Pass
    {
    public:
        virtual ~Pass() = default; ///< Destroys the pass through its interface.
        /**
         * @brief Returns a stable, human-readable pass name.
         *
         * @return Static pass name.
         */
        virtual std::string_view name() const = 0;
        /**
         * @brief Runs the transformation.
         *
         * @param[in,out] cir Representation to transform.
         * @return True when the pass modified the representation.
         */
        virtual bool run(CIR &cir) = 0; // returns true if IR was modified
    };

    /**
     * @brief Owns an ordered collection of passes and runs them to fixpoint.
     */
    class PassManager
    {
    public:
        /**
         * @brief Appends a pass to the pipeline.
         *
         * @param[in] pass Pass to own; `nullptr` is ignored.
         */
        void add_pass(std::unique_ptr<Pass> pass);
        /**
         * @brief Runs every pass until a full sweep reports no modification.
         *
         * @param[in,out] cir Representation to transform.
         * @return True when at least one pass modified the representation.
         */
        bool run(CIR &cir); // runs all passes until fixpoint
    };

} // namespace cora::cir

#endif // CORA_CIR_PASS_H
