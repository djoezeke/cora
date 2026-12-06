#include <ccrt/ccrt.h>

void* memcpy(void* restrict dst, const void* restrict src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;

    // Word-aligned fast path
    if ((((uintptr_t)d | (uintptr_t)s) & (sizeof(uintptr_t) - 1)) == 0) {
        uintptr_t* dw = (uintptr_t*)d;
        const uintptr_t* sw = (const uintptr_t*)s;
        while (n >= sizeof(uintptr_t)) {
            *dw++ = *sw++;
            n -= sizeof(uintptr_t);
        }
        d = (uint8_t*)dw;
        s = (const uint8_t*)sw;
    }

    while (n-- > 0) {
        *d++ = *s++;
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;

    if (d == s || n == 0) {
        return dst;
    }

    if ((uintptr_t)d < (uintptr_t)s) {
        return memcpy(dst, src, n);
    }

    for (size_t i = n; i > 0; --i) {
        d[i - 1] = s[i - 1];
    }
    return dst;
}

void* memset(void* dst, int c, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    uint8_t byte = (uint8_t)c;

    if (((uintptr_t)d & (sizeof(uintptr_t) - 1)) == 0 && n >= sizeof(uintptr_t)) {
        uintptr_t word = 0;
        for (size_t i = 0; i < sizeof(uintptr_t); ++i) {
            word = (word << 8) | byte;
        }
        uintptr_t* dw = (uintptr_t*)d;
        while (n >= sizeof(uintptr_t)) {
            *dw++ = word;
            n -= sizeof(uintptr_t);
        }
        d = (uint8_t*)dw;
    }

    while (n-- > 0) {
        *d++ = byte;
    }
    return dst;
}

int memcmp(const void* s1, const void* s2, size_t n) {
    const uint8_t* p1 = (const uint8_t*)s1;
    const uint8_t* p2 = (const uint8_t*)s2;
    for (size_t i = 0; i < n; ++i) {
        if (p1[i] != p2[i]) {
            return (int)p1[i] - (int)p2[i];
        }
    }
    return 0;
}
