#ifndef CORA_AIR_AIR_H
#define CORA_AIR_AIR_H

#include <vector>

namespace cora::air
{
    struct AIR
    {
                using EIndex = std::uint32_t;

        struct Inst
        {
            enum Tag {

            };

            union Data
            {
            };
            
            Tag tag;
            Data data;
        };
        
        private:
            std::vector<Inst> insts;
            std::vector<EIndex> extras;
            
        public:
    };
    
} // namespace cora::air

#endif // CORA_AIR_AIR_H
