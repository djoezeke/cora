#include <Cora/Safety/RegionSolve.h>

namespace cora::safety
{

    bool RegionSolve::solve()
    {
        reset();

        // Seed the closure from the raw facts.
        for (uint64_t ab : info_.facts.outlives)
        {
            closure_.insert(ab);
        }

        // Transitive closure (Floyd–Warshall-style fixpoint).
        bool changed = true;
        while (changed)
        {
            changed = false;
            for (uint64_t ab : closure_)
            {
                const uint32_t a = static_cast<uint32_t>(ab >> 32);
                const uint32_t b = static_cast<uint32_t>(ab & 0xFFFFFFFFu);
                for (uint64_t bc : closure_)
                {
                    const uint32_t b2 = static_cast<uint32_t>(bc >> 32);
                    const uint32_t c = static_cast<uint32_t>(bc & 0xFFFFFFFFu);
                    if (b != b2)
                        continue;
                    const uint64_t ac = (static_cast<uint64_t>(a) << 32) | c;
                    if (closure_.insert(ac).second)
                        changed = true;
                }
            }
        }

        solved_ = true;
        return true;
    }

    bool RegionSolve::outlives(RegionId a, RegionId b) const
    {
        // Reflexive and transitive. 'static outlives everything.
        if (a == b)
            return true;
        if (a == info_.regions.static_region())
            return true;
        return closure_.count((static_cast<uint64_t>(a) << 32) | b) != 0;
    }

    void RegionSolve::reset()
    {
        closure_.clear();
        solved_ = false;
    }

} // namespace cora::safety