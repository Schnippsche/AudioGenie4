// SPDX-License-Identifier: LGPL-2.1-or-later
#include "counting_allocator.hpp"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

std::atomic<uint64_t> g_current{0};
std::atomic<uint64_t> g_peak{0};

// In front of every block (at the aligned address minus the size of this struct): where malloc put it and how many bytes were asked for.
struct Header {
    void* raw;
    uint64_t size;
};

constexpr std::size_t kMinAlign = alignof(std::max_align_t) > alignof(Header) ? alignof(std::max_align_t) : alignof(Header);

void* counted_alloc(std::size_t size, std::size_t align) noexcept {
    if (align < kMinAlign) align = kMinAlign;
    const std::size_t total = size + align + sizeof(Header);
    if (total < size) return nullptr;
    char* raw = static_cast<char*>(std::malloc(total));
    if (raw == nullptr) return nullptr;
    const uintptr_t p = (reinterpret_cast<uintptr_t>(raw) + sizeof(Header) + align - 1) & ~(static_cast<uintptr_t>(align) - 1);
    Header* h = reinterpret_cast<Header*>(p) - 1;
    h->raw = raw;
    h->size = size;
    const uint64_t now = g_current.fetch_add(size) + size;
    uint64_t peak = g_peak.load();
    while (now > peak && !g_peak.compare_exchange_weak(peak, now)) {
    }
    return reinterpret_cast<void*>(p);
}

void counted_free(void* p) noexcept {
    if (p == nullptr) return;
    Header* h = static_cast<Header*>(p) - 1;
    g_current.fetch_sub(h->size);
    std::free(h->raw);
}

void* alloc_or_throw(std::size_t size, std::size_t align) {
    for (;;) {
        if (void* p = counted_alloc(size, align)) return p;
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) throw std::bad_alloc();
        handler();
    }
}

}  // namespace

namespace ag4test {

void reset_peak() { g_peak.store(g_current.load()); }
uint64_t current_bytes() { return g_current.load(); }
uint64_t peak_bytes() { return g_peak.load(); }

}  // namespace ag4test

void* operator new(std::size_t n) { return alloc_or_throw(n, 0); }
void* operator new[](std::size_t n) { return alloc_or_throw(n, 0); }
void* operator new(std::size_t n, std::align_val_t a) { return alloc_or_throw(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return alloc_or_throw(n, static_cast<std::size_t>(a)); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return counted_alloc(n, 0); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return counted_alloc(n, 0); }
void* operator new(std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return counted_alloc(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return counted_alloc(n, static_cast<std::size_t>(a)); }
void operator delete(void* p) noexcept { counted_free(p); }
void operator delete[](void* p) noexcept { counted_free(p); }
void operator delete(void* p, std::size_t) noexcept { counted_free(p); }
void operator delete[](void* p, std::size_t) noexcept { counted_free(p); }
void operator delete(void* p, std::align_val_t) noexcept { counted_free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { counted_free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { counted_free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { counted_free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { counted_free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { counted_free(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { counted_free(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { counted_free(p); }
