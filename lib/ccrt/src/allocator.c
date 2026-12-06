#include <ccrt/ccrt.h>

void* cora_alloc(cora_allocator_t allocator, size_t size, size_t align) {
    if (size == 0 || allocator.alloc == NULL) {
        return NULL;
    }
    if (align == 0) {
        align = sizeof(void*);
    }
    return allocator.alloc(allocator.ctx, size, align);
}

void* cora_realloc(cora_allocator_t allocator, void* ptr, size_t old_size, size_t new_size, size_t align) {
    if (new_size == 0) {
        cora_free(allocator, ptr, old_size, align);
        return NULL;
    }
    if (ptr == NULL) {
        return cora_alloc(allocator, new_size, align);
    }
    if (align == 0) {
        align = sizeof(void*);
    }
    if (allocator.realloc != NULL) {
        return allocator.realloc(allocator.ctx, ptr, old_size, new_size, align);
    }

    // Stateless fallback using provided alloc + built-in memcpy + free
    void* new_ptr = cora_alloc(allocator, new_size, align);
    if (new_ptr == NULL) {
        return NULL;
    }

    size_t copy_size = old_size < new_size ? old_size : new_size;
    memcpy(new_ptr, ptr, copy_size);
    cora_free(allocator, ptr, old_size, align);
    return new_ptr;
}

void cora_free(cora_allocator_t allocator, void* ptr, size_t size, size_t align) {
    if (ptr == NULL || allocator.free == NULL) {
        return;
    }
    if (align == 0) {
        align = sizeof(void*);
    }
    allocator.free(allocator.ctx, ptr, size, align);
}
