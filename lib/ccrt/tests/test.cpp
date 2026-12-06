#include <catch2/catch_test_macros.hpp>
#include <array>
#include <csetjmp>
#include <cstdint>
#include <cstring>

#include <ccrt/ccrt.h>

namespace {

// ============================================================================
// Mock Bump Allocator Context (Zero Global State)
// ============================================================================
struct MockArena {
    uint8_t* buffer = nullptr;
    size_t capacity = 0;
    size_t offset = 0;
    size_t alloc_calls = 0;
    size_t realloc_calls = 0;
    size_t free_calls = 0;
};

void* mock_alloc(void* ctx, size_t size, size_t align) {
    auto* arena = static_cast<MockArena*>(ctx);
    arena->alloc_calls++;

    uintptr_t base = reinterpret_cast<uintptr_t>(arena->buffer);
    uintptr_t curr = base + arena->offset;
    uintptr_t mask = align - 1;
    uintptr_t aligned = (curr + mask) & ~mask;
    size_t new_off = static_cast<size_t>(aligned - base) + size;

    if (new_off > arena->capacity) {
        return nullptr;
    }
    arena->offset = new_off;
    return reinterpret_cast<void*>(aligned);
}

void* mock_realloc(void* ctx, void* ptr, size_t old_size, size_t new_size, size_t align) {
    auto* arena = static_cast<MockArena*>(ctx);
    arena->realloc_calls++;

    void* next = mock_alloc(ctx, new_size, align);
    if (next && ptr) {
        size_t n = old_size < new_size ? old_size : new_size;
        ::memcpy(next, ptr, n);
    }
    return next;
}

void mock_free(void* ctx, void* /*ptr*/, size_t /*size*/, size_t /*align*/) {
    auto* arena = static_cast<MockArena*>(ctx);
    arena->free_calls++;
}

ml_allocator_t make_mock_allocator(MockArena& arena, bool provide_realloc = true) {
    return ml_allocator_t{
        .ctx = &arena,
        .alloc = mock_alloc,
        .realloc = provide_realloc ? mock_realloc : nullptr,
        .free = mock_free,
    };
}

// ============================================================================
// Strong-Symbol Override for `ml_on_panic` (Tests Link-Time Resolution)
// ============================================================================
std::jmp_buf g_panic_jmp;
bool g_intercept_panic = false;
ml_str_t g_last_panic_msg{};
uint32_t g_last_panic_line = 0;

} // namespace

extern "C" _Noreturn void ml_on_panic(ml_str_t msg, ml_str_t /*file*/, uint32_t line) {
    if (g_intercept_panic) {
        g_last_panic_msg = msg;
        g_last_panic_line = line;
        std::longjmp(g_panic_jmp, 1);
    }
    for (;;) {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_trap();
#endif
    }
}

// ============================================================================
// Catch2 Test Cases
// ============================================================================

TEST_CASE("Runtime Allocator Dispatch & Alignment", "[runtime][alloc]") {
    alignas(64) std::array<uint8_t, 512> storage{};
    MockArena arena{storage.data(), storage.size()};
    ml_allocator_t alloc = make_mock_allocator(arena);

    SECTION("Zero-size or null alloc function returns nullptr safely") {
        REQUIRE(ml_alloc(alloc, 0, 8) == nullptr);

        ml_allocator_t empty{};
        REQUIRE(ml_alloc(empty, 16, 8) == nullptr);
        ml_free(empty, storage.data(), 16, 8); // Must not crash
    }

    SECTION("Respects power-of-two alignments") {
        void* p1 = ml_alloc(alloc, 3, 1);
        REQUIRE(p1 != nullptr);

        void* p2 = ml_alloc(alloc, 16, 32);
        REQUIRE(p2 != nullptr);
        REQUIRE((reinterpret_cast<uintptr_t>(p2) % 32) == 0);
        REQUIRE(arena.alloc_calls == 2);
    }

    SECTION("Fallback realloc copies data when realloc callback is null") {
        ml_allocator_t no_realloc_alloc = make_mock_allocator(arena, /*provide_realloc=*/false);

        auto* nums = static_cast<uint32_t*>(ml_alloc(no_realloc_alloc, 4 * sizeof(uint32_t), alignof(uint32_t)));
        REQUIRE(nums != nullptr);
        nums[0] = 10;
        nums[1] = 20;
        nums[2] = 30;
        nums[3] = 40;

        auto* grown = static_cast<uint32_t*>(
            ml_realloc(no_realloc_alloc, nums, 4 * sizeof(uint32_t), 8 * sizeof(uint32_t), alignof(uint32_t))
        );
        REQUIRE(grown != nullptr);
        REQUIRE(grown != nums);
        REQUIRE(grown[0] == 10);
        REQUIRE(grown[3] == 40);
        REQUIRE(arena.free_calls == 1);
    }

    SECTION("Realloc with new_size == 0 frees memory and returns nullptr") {
        void* p = ml_alloc(alloc, 32, 8);
        REQUIRE(p != nullptr);
        REQUIRE(ml_realloc(alloc, p, 32, 0, 8) == nullptr);
        REQUIRE(arena.free_calls == 1);
    }
}

TEST_CASE("Runtime Built-in Memory Intrinsics", "[runtime][memops]") {
    SECTION("memcpy handles aligned word fast-path and unaligned trailing bytes") {
        alignas(16) std::array<uint8_t, 64> src{};
        alignas(16) std::array<uint8_t, 64> dst{};
        for (size_t i = 0; i < src.size(); ++i) {
            src[i] = static_cast<uint8_t>(i + 1);
        }

        // Test odd length (37 bytes) to exercise both word loop and byte tail
        void* ret = memcpy(dst.data(), src.data(), 37);
        REQUIRE(ret == dst.data());
        for (size_t i = 0; i < 37; ++i) {
            REQUIRE(dst[i] == src[i]);
        }
        REQUIRE(dst[37] == 0);
    }

    SECTION("memmove handles overlapping forward and backward ranges") {
        char buf[] = "abcdefghij";

        // Shift right (overlapping: dst > src)
        memmove(buf + 2, buf, 5);
        REQUIRE(std::strncmp(buf, "ababcdehij", 10) == 0);

        // Shift left (overlapping: dst < src)
        memmove(buf, buf + 2, 5);
        REQUIRE(std::strncmp(buf, "abcdebehij", 10) == 0);
    }

    SECTION("memset fills aligned and unaligned buffers accurately") {
        alignas(16) std::array<uint8_t, 45> buf{};
        void* ret = memset(buf.data() + 1, 0xAB, 39);
        REQUIRE(ret == buf.data() + 1);
        REQUIRE(buf[0] == 0x00);
        for (size_t i = 1; i <= 39; ++i) {
            REQUIRE(buf[i] == 0xAB);
        }
        REQUIRE(buf[40] == 0x00);
    }

    SECTION("memcmp compares lexicographically") {
        const uint8_t a[] = {1, 2, 3, 4};
        const uint8_t b[] = {1, 2, 3, 4};
        const uint8_t c[] = {1, 2, 5, 0};

        REQUIRE(memcmp(a, b, 4) == 0);
        REQUIRE(memcmp(a, c, 4) < 0);
        REQUIRE(memcmp(c, a, 4) > 0);
        REQUIRE(memcmp(a, c, 0) == 0);
    }
}

TEST_CASE("Runtime Link-Time Panic Override", "[runtime][panic]") {
    const char* text = "index out of bounds";
    const char* file = "vec.lang";
    ml_str_t msg{reinterpret_cast<const uint8_t*>(text), 19};
    ml_str_t src_file{reinterpret_cast<const uint8_t*>(file), 8};

    g_intercept_panic = true;
    if (setjmp(g_panic_jmp) == 0) {
        ml_panic(msg, src_file, 42);
    }
    g_intercept_panic = false;

    REQUIRE(g_last_panic_line == 42);
    REQUIRE(g_last_panic_msg.len == 19);
    REQUIRE(std::memcmp(g_last_panic_msg.ptr, text, 19) == 0);
}
