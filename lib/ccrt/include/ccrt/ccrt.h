#ifndef CORA_CCRT_CCRT_H
#define CORA_CCRT_CCRT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t* ptr;
    size_t len;
} cora_str_t;

// ============================================================================
// 1. Stateless Explicit Allocator Interface (Zig-style, zero global state)
// ============================================================================
typedef struct {
    void* ctx;
    void* (*alloc)(void* ctx, size_t size, size_t align);
    void* (*realloc)(void* ctx, void* ptr, size_t old_size, size_t new_size, size_t align);
    void  (*free)(void* ctx, void* ptr, size_t size, size_t align);
} cora_allocator_t;

// Stateless inline/intrinsic helpers operating on caller-owned allocator state
void* cora_alloc(cora_allocator_t allocator, size_t size, size_t align);
void* cora_realloc(cora_allocator_t allocator, void* ptr, size_t old_size, size_t new_size, size_t align);
void  cora_free(cora_allocator_t allocator, void* ptr, size_t size, size_t align);

// ============================================================================
// 2. Link-Time Overridable Panic Handler (Rust #[panic_handler] style)
// ============================================================================
// Weak default traps immediately; hosted/BSP targets can define a strong symbol
_Noreturn void cora_on_panic(cora_str_t msg, cora_str_t file, uint32_t line);
_Noreturn void cora_panic(cora_str_t msg, cora_str_t file, uint32_t line);

// ============================================================================
// 3. Built-in Memory Intrinsics (Stateless, required by C & LLVM backends)
// ============================================================================
void* memcpy(void* restrict dst, const void* restrict src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
void* memset(void* dst, int c, size_t n);
int   memcmp(const void* s1, const void* s2, size_t n);

#ifdef __cplusplus
}
#endif

#endif // CORA_CCRT_CCRT_H
