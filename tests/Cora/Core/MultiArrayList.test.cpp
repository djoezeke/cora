#include <Cora/Support/MultiArrayList.h>

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

namespace
{
    struct MultiArrayRecord
    {
        bool enabled = false;
        int value = 0;
    };

    struct ThrowingValue
    {
        static bool throw_on_move;

        ThrowingValue() = default;
        ThrowingValue(const ThrowingValue &) = default;
        ThrowingValue(ThrowingValue &&)
        {
            if (throw_on_move)
                throw std::runtime_error("move failed");
        }
    };

    bool ThrowingValue::throw_on_move = false;

    struct ThrowingRecord
    {
        int value = 0;
        ThrowingValue throwing;
    };
} // namespace

REGISTER_MULTI_ARRAY_STRUCT(MultiArrayRecord, enabled, value);
REGISTER_MULTI_ARRAY_STRUCT(ThrowingRecord, value, throwing);

static_assert(cora::StructTraits<MultiArrayRecord>::field_count == 2,
              "field registration is part of the list contract");
static_assert(cora::StructTraits<ThrowingRecord>::field_count == 2,
              "field registration is part of the list contract");

TEST_CASE("MultiArrayList keeps columns aligned and returns usable field views",
          "[core][multi-array-list]")
{
    using List = cora::MultiArrayList<MultiArrayRecord>;
    using Field = List::Field;
    List values;

    values.reserve(4);
    REQUIRE(values.capacity() >= 4);
    values.append_assume_capacity(MultiArrayRecord{true, 10});
    values.append_assume_capacity(MultiArrayRecord{false, 20});

    auto fields = values.get(0);
    std::get<0>(fields) = false;
    std::get<1>(fields) = 11;
    CHECK_FALSE(values.item<Field::enabled>(0));
    CHECK(values.item<Field::value>(0) == 11);

    const auto slice = values.slice();
    CHECK(slice.size() == 2);
    CHECK_FALSE(slice.item<Field::enabled>(0));
    CHECK(slice.get(1).value == 20);

    values.ordered_remove(0);
    REQUIRE(values.size() == 1);
    CHECK(values[0].value == 20);
    values.append(MultiArrayRecord{true, 30});
    values.swap_remove(0);
    REQUIRE(values.size() == 1);
    CHECK(values[0].value == 30);
    values.clear_retaining_capacity();
    CHECK(values.empty());
    CHECK(values.capacity() >= 4);
}

TEST_CASE("MultiArrayList rolls back partially appended columns",
          "[core][multi-array-list]")
{
    using List = cora::MultiArrayList<ThrowingRecord>;
    using Field = List::Field;
    List values;
    values.reserve(1);
    const ThrowingRecord value{};

    ThrowingValue::throw_on_move = true;
    REQUIRE_THROWS(values.add(value));
    ThrowingValue::throw_on_move = false;

    CHECK(values.empty());
    CHECK(values.items<Field::value>().empty());
    CHECK(values.items<Field::throwing>().empty());
}
