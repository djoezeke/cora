/**
 * @file TypeCheckPass.cpp
 * @brief Implements function-body type checking.
 */
#include "TypeCheckPass.h"
#include "Body.h"

namespace cora::sema {

bool TypeCheckPass::run(std::uint32_t decl, const Ctx& ctx, CheckedBody& out) {
    BodyBuilder builder(m_a, ctx, BodyBuilder::Mode::Function, nullptr);
    return builder.checkFunction(decl, out);
}

}  // namespace cora::sema
