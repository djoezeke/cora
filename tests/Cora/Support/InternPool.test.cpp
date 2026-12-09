#include <Cora/Support/InternPool.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

using cora::core::FileID;
using cora::support::DependencyKind;
using cora::support::InternPool;
using cora::support::TypeTag;

TEST_CASE("InternPool deduplicates strings and symbols", "[support][internpool]")
{
    InternPool pool;
    const auto before = pool.stats();

    const auto first = pool.intern_string("alpha");
    REQUIRE(first != 0);
    REQUIRE(pool.string(first) == "alpha");
    REQUIRE(pool.string_or_empty(first) == "alpha");
    REQUIRE(pool.string_or_empty(0).empty());

    const auto second = pool.intern_string("alpha");
    REQUIRE(second == first);
    REQUIRE(pool.stats().strings == before.strings + 1);
    REQUIRE(pool.stats().string_hits >= before.string_hits + 1);

    const auto symbol = pool.intern_symbol("main");
    REQUIRE(symbol != 0);
    REQUIRE(pool.symbol_name(symbol) == "main");
    REQUIRE(pool.intern_symbol("main") == symbol);
}

TEST_CASE("InternPool canonicalizes primitive and composite types",
          "[support][internpool][types]")
{
    InternPool pool;

    const auto i32 = pool.int_type(32);
    REQUIRE(i32 != 0);
    REQUIRE(pool.int_type(32) == i32);
    REQUIRE(pool.parse_type("i32") == i32);
    REQUIRE(pool.type(i32).key.tag == TypeTag::Int);
    REQUIRE(pool.type(i32).key.bit_width == 32);
    REQUIRE(pool.type(i32).key.is_signed);

    const auto u8 = pool.int_type(8, false);
    REQUIRE(pool.type(u8).key.tag == TypeTag::UInt);
    REQUIRE_FALSE(pool.type(u8).key.is_signed);

    const auto pointer = pool.pointer(i32);
    REQUIRE(pointer != 0);
    REQUIRE(pool.pointer(i32) == pointer);
    REQUIRE(pool.pointee(pointer) == i32);

    const auto array = pool.array(i32, 4);
    REQUIRE(pool.array(i32, 4) == array);
    REQUIRE(pool.element(array) == i32);
    REQUIRE(pool.type(array).key.length == 4);

    const auto function = pool.function({i32, i32}, i32);
    REQUIRE(pool.function({i32, i32}, i32) == function);
    REQUIRE(pool.type(function).key.params.size() == 2);
    REQUIRE(pool.type(function).key.return_type == i32);

    REQUIRE(pool.describe(i32) == "i32");
    REQUIRE_FALSE(pool.describe(pointer).empty());
}

TEST_CASE("InternPool interns struct definitions and fields",
          "[support][internpool][struct]")
{
    InternPool pool;
    const auto i32 = pool.int_type(32);
    const auto x = pool.intern_string("x");
    const auto y = pool.intern_string("y");

    const auto point = pool.define_struct(
        "Point", {{x, i32, 0}, {y, i32, 1}});
    REQUIRE(point != 0);
    REQUIRE(pool.fields(point).size() == 2);

    const auto *field = pool.find_field(point, "x");
    REQUIRE(field != nullptr);
    REQUIRE(field->type == i32);
    REQUIRE(field->offset == 0);
    REQUIRE(pool.find_field(point, "z") == nullptr);
    REQUIRE(pool.struct_type("Point") == point);
}

TEST_CASE("InternPool deduplicates comptime values", "[support][internpool][values]")
{
    InternPool pool;
    const auto i32 = pool.int_type(32);

    const auto answer = pool.intern_int(42, i32);
    REQUIRE(answer != 0);
    REQUIRE(pool.intern_int(42, i32) == answer);
    REQUIRE(pool.value(answer).key.tag == cora::support::ValueTag::Int);
    REQUIRE(pool.value(answer).key.bits == 42);

    const auto floating = pool.intern_float(3.5);
    REQUIRE(pool.intern_float(3.5) == floating);

    const auto truth = pool.intern_bool(true);
    REQUIRE(pool.intern_bool(true) == truth);
    REQUIRE(pool.intern_bool(false) != truth);

    const auto text = pool.intern_string_value("hello");
    REQUIRE(pool.value(text).key.string != 0);
    REQUIRE(pool.string(pool.value(text).key.string) == "hello");

    const auto aggregate = pool.intern_aggregate({answer, truth});
    REQUIRE(pool.intern_aggregate({answer, truth}) == aggregate);
    REQUIRE(pool.value(aggregate).key.elements.size() == 2);
}

TEST_CASE("InternPool tracks dependencies and detects cycles",
          "[support][internpool][dependencies]")
{
    InternPool pool;
    const auto label = pool.intern_string("module");
    pool.add_dependency(1, 2, DependencyKind::Import, label);
    pool.add_dependency(1, 2, DependencyKind::Import, label);
    pool.add_dependency(2, 3, DependencyKind::Import);

    const auto dependencies = pool.dependencies_of(1);
    REQUIRE(dependencies.size() == 1);
    REQUIRE(dependencies.front().from == 1);
    REQUIRE(dependencies.front().to == 2);
    REQUIRE(dependencies.front().kind == DependencyKind::Import);

    const auto dependents = pool.dependents_of(2);
    REQUIRE(dependents.size() == 1);
    REQUIRE(dependents.front().from == 1);

    const std::vector<FileID> order = pool.topological_order({1});
    REQUIRE(order == std::vector<FileID>{1, 2, 3});
    REQUIRE_FALSE(pool.has_cycle());

    std::vector<FileID> cycle;
    pool.add_dependency(3, 1, DependencyKind::Import);
    REQUIRE(pool.has_cycle(&cycle));
    REQUIRE(cycle.size() >= 2);
    REQUIRE(cycle.front() == cycle.back());
}
