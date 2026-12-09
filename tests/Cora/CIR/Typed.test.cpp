#include <Cora/CIR/Builder.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Verifier.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

using cora::cir::Builder;
using cora::cir::CIR;
using cora::cir::Inst;
using cora::cir::InstRef;
using cora::cir::TypeInfo;
using cora::cir::TypeKind;
using cora::cir::Verifier;

namespace
{
    struct TypedFixture
    {
        CIR cir;
        Builder builder{cir};
        std::uint32_t i32 = cir.intern_type("i32");
        std::uint32_t boolean = cir.intern_type("bool");

        InstRef value(std::int64_t literal, std::uint32_t type)
        {
            const InstRef ref = builder.int_lit(literal);
            cir.set_value_info(ref, {type, false});
            return ref;
        }

        InstRef function(InstRef body, std::vector<InstRef> params)
        {
            const InstRef fn = builder.function("f", "i32", params, body);
            TypeInfo info;
            info.kind = TypeKind::Function;
            info.result = i32;
            info.params.assign(params.size(), i32);
            cir.set_value_info(fn, {cir.intern_type(info), false});
            return fn;
        }
    };
} // namespace

TEST_CASE("CIR interns canonical typed values", "[cir][types]")
{
    CIR cir;
    const std::uint32_t i32 = cir.intern_type("i32");
    REQUIRE(i32 != 0);
    REQUIRE(cir.intern_type("i32") == i32);
    REQUIRE(cir.type_info(i32).kind == TypeKind::Int);
    REQUIRE(cir.type_info(i32).bit_width == 32);

    TypeInfo pointer;
    pointer.kind = TypeKind::Pointer;
    pointer.element = i32;
    pointer.display = "*i32";
    const std::uint32_t pointer_id = cir.intern_type(pointer);
    REQUIRE(pointer_id != 0);
    REQUIRE(cir.type_info(pointer_id).kind == TypeKind::Pointer);
    REQUIRE(cir.type_info(pointer_id).element == i32);
    REQUIRE(cir.intern_type(pointer) == pointer_id);
}

TEST_CASE("Verifier accepts consistent typed arithmetic", "[cir][types][verify]")
{
    TypedFixture fixture;
    const InstRef lhs = fixture.value(20, fixture.i32);
    const InstRef rhs = fixture.value(22, fixture.i32);
    const InstRef sum =
        fixture.builder.bin_op(Inst::Tag::add, lhs, rhs);
    fixture.cir.set_value_info(sum, {fixture.i32, false});

    const std::array<InstRef, 1> body{sum};
    const InstRef block = fixture.builder.block(body);
    (void)fixture.function(block, {lhs, rhs});

    std::string error;
    REQUIRE(fixture.cir.validate_cfg(&error));
    REQUIRE(error.empty());
    REQUIRE(Verifier::verify(fixture.cir, error));
    REQUIRE(error.empty());
}

TEST_CASE("Verifier rejects mismatched typed operands",
          "[cir][types][verify]")
{
    TypedFixture fixture;
    const InstRef lhs = fixture.value(1, fixture.i32);
    const InstRef rhs = fixture.value(0, fixture.boolean);
    const InstRef sum =
        fixture.builder.bin_op(Inst::Tag::add, lhs, rhs);
    fixture.cir.set_value_info(sum, {fixture.i32, false});

    const std::array<InstRef, 1> body{sum};
    const InstRef block = fixture.builder.block(body);
    (void)fixture.function(block, {lhs, rhs});

    std::string error;
    REQUIRE_FALSE(Verifier::verify(fixture.cir, error));
    REQUIRE(error.find("mismatched operand types") != std::string::npos);
}

TEST_CASE("Verifier rejects stores into non-place values",
          "[cir][types][verify]")
{
    TypedFixture fixture;
    const InstRef value = fixture.value(1, fixture.i32);
    const InstRef slot = fixture.builder.alloca_slot("x", "i32");
    fixture.cir.set_value_info(slot, {fixture.i32, false});
    const InstRef store = fixture.builder.store(slot, value);

    const std::array<InstRef, 1> body{store};
    const InstRef block = fixture.builder.block(body);
    (void)fixture.function(block, {});

    std::string error;
    REQUIRE_FALSE(Verifier::verify(fixture.cir, error));
    REQUIRE(error.find("stores into a non-place value") != std::string::npos);
}

TEST_CASE("Verifier rejects branches to non-block instructions",
          "[cir][types][cfg]")
{
    TypedFixture fixture;
    const InstRef literal = fixture.value(0, fixture.i32);
    const InstRef branch = fixture.builder.br(literal);

    const std::array<InstRef, 1> body{branch};
    const InstRef block = fixture.builder.block(body);
    (void)fixture.function(block, {});

    std::string error;
    REQUIRE_FALSE(Verifier::verify(fixture.cir, error));
    REQUIRE(error.find("invalid branch target") != std::string::npos);
}

TEST_CASE("CFG validation rejects unreachable blocks", "[cir][cfg]")
{
    CIR cir;
    Builder builder(cir);
    (void)builder.block({});

    std::string error;
    REQUIRE_FALSE(cir.validate_cfg(&error));
    REQUIRE(error.find("not reachable") != std::string::npos);
}
