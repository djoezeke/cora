#pragma once

#include <Cora/Safety/Place.h>
#include <Cora/Safety/Region.h>

#include <cstdint>
#include <vector>

namespace cora::safety
{

    enum class Mutability : uint8_t
    {
        Shared = 0,
        Unique = 1,
    };

    struct Loan
    {
        Place place;
        Mutability mutability = Mutability::Shared;
        RegionId region = 0;
        uint32_t issued_at = 0; // InstRef::index of the borrow instruction
    };

    using LoanId = uint32_t;

    class LoanTable
    {
    public:
        LoanId issue(Loan l)
        {
            LoanId id = static_cast<LoanId>(loans_.size());
            loans_.push_back(std::move(l));
            return id;
        }
        const Loan &at(LoanId id) const { return loans_.at(id); }
        uint32_t size() const noexcept { return static_cast<uint32_t>(loans_.size()); }

        const std::vector<Loan> &all() const noexcept { return loans_; }
        std::vector<Loan> &all_mut() noexcept { return loans_; }

        void clear() noexcept { loans_.clear(); }

    private:
        std::vector<Loan> loans_;
    };

} // namespace cora::safety