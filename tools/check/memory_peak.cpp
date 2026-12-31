// SPDX-License-Identifier: LGPL-2.1-or-later
// Measures the memory an analysis really uses against the limit of the budget (src/core/budget.hpp: Budget::memory counts what the analysis
// keeps and holds meanwhile, and max_memory_per_handle bounds it).  The tool replaces the global operator new/delete (every form) with counting
// versions that keep the size in a header in front of each block, and links the library statically, so it sees every C++ allocation of the
// library.  It uses the public C ABI only.
//
// Per file: R = heap the handle keeps after ag4_open, P = peak heap during ag4_open (both relative to the count before the open), and
//           P/limit = P against the configured AG4_OPT_MAX_MEMORY_PER_HANDLE.  The budget's own count (E) is not reported: it is no longer an
//           estimate to compare with, and the configuration accepts no limit below 1 MiB for a bisection through the ABI.
// Output: one line per file (container, size, status, R, P, P/limit), then a summary per container (count, median and max R, median and max P,
// max P/limit).  A file whose open fails (for example LIMIT_EXCEEDED) is listed with its status and counted as refused in the summary.  Reads only.
//
// Usage: ag4_memory_peak [--opt <id>=<value>]... <path or @listfile>...      (a list file has one UTF-8 path per line)
//   --opt   sets an integer option (ag4.h AG4_OPT_*) in every open, for example --opt 104=2000000 (AG4_OPT_MAX_ITEMS_PER_TAG)
// Run (x64 release): build\win-x64\bin\Release\ag4_memory_peak.exe @list.txt     (measure with 64-bit release builds only)

#include "ag4/ag4.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <new>
#include <string>
#include <utility>
#include <vector>

// ---- the counting allocator -------------------------------------------------------------------------------------------------------------

namespace {
std::atomic<uint64_t> g_current{0};
std::atomic<uint64_t> g_peak{0};

struct Header {
    void* raw;
    uint64_t size;
};

void* counted_alloc(std::size_t size, std::size_t align) noexcept {
    if (align < 16) align = 16;
    const std::size_t total = size + align + sizeof(Header);
    if (total < size) return nullptr;
    char* raw = static_cast<char*>(std::malloc(total));
    if (raw == nullptr) return nullptr;
    const uintptr_t p = (reinterpret_cast<uintptr_t>(raw) + sizeof(Header) + align - 1) & ~(static_cast<uintptr_t>(align) - 1);
    Header* h = reinterpret_cast<Header*>(p) - 1;
    h->raw = raw;
    h->size = size;
    const uint64_t now = g_current.fetch_add(size) + size;
    uint64_t pk = g_peak.load();
    while (now > pk && !g_peak.compare_exchange_weak(pk, now)) {}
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
        std::new_handler h = std::get_new_handler();
        if (h == nullptr) throw std::bad_alloc();
        h();
    }
}
}  // namespace

void* operator new(std::size_t n) { return alloc_or_throw(n, 16); }
void* operator new[](std::size_t n) { return alloc_or_throw(n, 16); }
void* operator new(std::size_t n, std::align_val_t a) { return alloc_or_throw(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return alloc_or_throw(n, static_cast<std::size_t>(a)); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return counted_alloc(n, 16); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return counted_alloc(n, 16); }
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

// ---- the measurement --------------------------------------------------------------------------------------------------------------------

namespace {
using OptList = std::vector<std::pair<int32_t, int64_t>>;

const char* container_name(int c) {
    switch (c) {
        case AG4_CONTAINER_MPEG_AUDIO: return "mpeg";
        case AG4_CONTAINER_MP4: return "mp4";
        case AG4_CONTAINER_FLAC: return "flac";
        case AG4_CONTAINER_OGG: return "ogg";
        case AG4_CONTAINER_WAV: return "wav";
        case AG4_CONTAINER_RF64: return "rf64";
        case AG4_CONTAINER_RIFX: return "rifx";
        case AG4_CONTAINER_ASF: return "asf";
        case AG4_CONTAINER_MONKEYS_AUDIO: return "ape";
        case AG4_CONTAINER_WAVPACK: return "wavpack";
        case AG4_CONTAINER_TTA: return "tta";
        case AG4_CONTAINER_MUSEPACK: return "mpc";
        case AG4_CONTAINER_AIFF: return "aiff";
        case AG4_CONTAINER_BW64: return "bw64";
        default: return "unknown";
    }
}

struct OpenResult {
    ag4_status status = AG4_OK;
    uint64_t kept = 0;   // R
    uint64_t peak = 0;   // P
    int container = 0;
    std::string message;   // the error message of a failed open
};

// Opens the file with the default memory limit through the C ABI and measures; the handle is closed before it returns.
OpenResult measure(const std::string& path, const OptList& opts) {
    OpenResult r;
    ag4_config* cfg = nullptr;
    ag4_config_create(&cfg, nullptr);
    for (const auto& o : opts) ag4_config_set_int(cfg, o.first, o.second, nullptr);
    ag4_call_options co;
    std::memset(&co, 0, sizeof co);
    co.struct_size = sizeof co;
    co.config = cfg;
    const uint64_t base = g_current.load();
    g_peak.store(base);
    ag4_file* f = nullptr;
    ag4_error* err = nullptr;
    r.status = ag4_open(path.c_str(), &co, &f, &err);
    if (err != nullptr) {
        char buf[512];
        int32_t needed = 0;
        if (r.status < 0 && ag4_error_message(err, buf, sizeof buf, &needed) >= 0) r.message = buf;
        ag4_error_free(err);
    }
    r.peak = g_peak.load() - base;
    r.kept = g_current.load() - base;
    if (f != nullptr) {
        ag4_identity id;
        std::memset(&id, 0, sizeof id);
        id.struct_size = sizeof id;
        if (ag4_get_identity(f, &id, nullptr) == AG4_OK) r.container = id.container;
        ag4_close(f);
    }
    ag4_config_free(cfg);
    return r;
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

struct Summary {
    std::vector<double> r, p;
    double max_ratio = 0;   // the largest P / limit
    std::size_t refused = 0;
};
}  // namespace

int main(int argc, char** argv) {
    OptList opts;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--opt" && i + 1 < argc) {
            const std::string kv = argv[++i];
            const std::size_t eq = kv.find('=');
            if (eq == std::string::npos) { std::fprintf(stderr, "bad --opt %s\n", kv.c_str()); return 2; }
            opts.emplace_back(std::atoi(kv.substr(0, eq).c_str()), std::atoll(kv.c_str() + eq + 1));
        } else if (!a.empty() && a[0] == '@') {
            std::ifstream in(a.substr(1));
            std::string line;
            while (std::getline(in, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (!line.empty()) paths.push_back(line);
            }
        } else {
            paths.push_back(a);
        }
    }

    // The default limit: read from a fresh configuration (a --opt for the memory limit replaces it).
    int64_t default_limit = 0;
    {
        ag4_config* cfg = nullptr;
        ag4_config_create(&cfg, nullptr);
        for (const auto& o : opts) ag4_config_set_int(cfg, o.first, o.second, nullptr);
        ag4_config_get_int(cfg, AG4_OPT_MAX_MEMORY_PER_HANDLE, &default_limit, nullptr);
        ag4_config_free(cfg);
    }

    std::map<std::string, Summary> sums;
    std::printf("%-8s %12s %-14s %12s %12s %9s  %s\n", "format", "size", "status", "R", "P", "P/limit", "file");
    for (const std::string& path : paths) {
        uint64_t size = 0;
        std::error_code ec;
        const auto fsz = std::filesystem::file_size(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
        if (!ec) size = static_cast<uint64_t>(fsz);
        const OpenResult full = measure(path, opts);
        const double ratio = default_limit > 0 ? double(full.peak) / double(default_limit) : 0;
        const bool failed = full.status < 0;
        const char* name = failed ? "-" : container_name(full.container);
        std::printf("%-8s %12llu %-14s %12llu %12llu %9.3f  %s%s%s%s\n", name, static_cast<unsigned long long>(size),
                    failed ? ag4_status_name(full.status) : "OK", static_cast<unsigned long long>(full.kept),
                    static_cast<unsigned long long>(full.peak), ratio, path.c_str(), failed ? " (" : "", failed ? full.message.c_str() : "",
                    failed ? ")" : "");
        std::fflush(stdout);
        Summary& s = sums[name];
        if (failed) {
            ++s.refused;
        } else {
            s.r.push_back(double(full.kept));
            s.p.push_back(double(full.peak));
        }
        s.max_ratio = std::max(s.max_ratio, ratio);
    }

    std::printf("\ndefault max_memory_per_handle = %lld\n", static_cast<long long>(default_limit));
    std::printf("%-8s %6s %8s %12s %12s %12s %12s %10s\n", "format", "count", "refused", "med R", "max R", "med P", "max P", "max P/lim");
    for (auto& [name, s] : sums) {
        std::printf("%-8s %6zu %8zu %12.0f %12.0f %12.0f %12.0f %10.3f\n", name.c_str(), s.r.size(), s.refused, median(s.r),
                    s.r.empty() ? 0.0 : *std::max_element(s.r.begin(), s.r.end()), median(s.p),
                    s.p.empty() ? 0.0 : *std::max_element(s.p.begin(), s.p.end()), s.max_ratio);
    }
    return 0;
}
