#include <Cora/Safety/SafetyInfo.h">

namespace cora::safety
{

    void SafetyInfo::clear()
    {
        regions.clear();
        loans.clear();
        facts.clear();
        inst_src_locs.clear();
    }

} // namespace cora::safety