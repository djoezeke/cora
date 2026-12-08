#pragma once

#include <Cora/AIR/AIR.h>
#include <Cora/Safety/BorrowCheck.h>
#include <Cora/Safety/SafetyInfo.h>

namespace cora::safety
{

    // ===========================================================================
    // SafetyPipeline — orchestrates the Safety passes.
    //
    // Usage:
    //   SafetyInfo info;
    //   // ... Sema populates both Air and info via SafetyBuilder ...
    //   auto result = SafetyPipeline::run(air, info);
    //   if (!result.ok) { /* report errors */ }
    // ===========================================================================
    struct SafetyPipelineResult
    {
        bool ok = true;
        std::vector<BorrowError> errors;
    };

    class SafetyPipeline
    {
    public:
        static SafetyPipelineResult run(const air::Air &air, SafetyInfo &info)
        {
            BorrowCheck bc(info);
            BorrowCheckResult r = bc.run(air);

            SafetyPipelineResult out;
            out.ok = r.ok;
            out.errors = std::move(r.errors);
            return out;
        }
    };

} // namespace cora::safety