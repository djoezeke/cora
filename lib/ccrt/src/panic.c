#include <ccrt/ccrt.h>

#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
_Noreturn void cora_on_panic(cora_str_t msg, cora_str_t file, uint32_t line) {
    (void)msg;
    (void)file;
    (void)line;
    for (;;) {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_trap();
#endif
    }
}

_Noreturn void cora_panic(cora_str_t msg, cora_str_t file, uint32_t line) {
    cora_on_panic(msg, file, line);
}
