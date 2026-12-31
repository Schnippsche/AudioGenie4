// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#else
#include <unistd.h>
#endif

namespace testsupport {

namespace fs = std::filesystem;

// The process in the name of every test directory: several parts of the suite run at the same time (tests/CMakeLists.txt).
inline std::string process_id() {
#ifdef _WIN32
    return std::to_string(GetCurrentProcessId());
#else
    return std::to_string(getpid());
#endif
}

// Removes a directory tree.  On Windows a path longer than 260 characters can only be removed with the extended prefix.
inline void remove_tree(const fs::path& dir) {
    std::error_code ec;
#ifdef _WIN32
    fs::path absolute = fs::absolute(dir, ec);
    if (!ec) {
        absolute.make_preferred();
        fs::remove_all(fs::path(L"\\\\?\\" + absolute.wstring()), ec);
        return;
    }
#endif
    fs::remove_all(dir, ec);
}

// A directory under the system temp directory that is removed with everything in it.
class TempDir {
public:
    TempDir() {
        static std::atomic<unsigned> counter{0};
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() / ("ag4-test-" + process_id() + "-" + std::to_string(ticks) + "-" + std::to_string(counter++));
        fs::create_directories(path_);
    }
    ~TempDir() { remove_tree(path_); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

inline std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

inline void write_file(const fs::path& p, std::span<const std::byte> data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

inline std::vector<std::byte> read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<std::byte>(raw[i]);
    return bytes;
}

inline void append_file(const fs::path& p, std::span<const std::byte> data) {
    std::ofstream out(p, std::ios::binary | std::ios::app);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

// Deterministic content: byte i of a file with the given seed.
inline std::byte pattern_byte(uint64_t i, uint32_t seed = 1) {
    return static_cast<std::byte>((i * 31 + (i >> 8) * 7 + seed) & 0xFF);
}

inline std::vector<std::byte> pattern(size_t n, uint32_t seed = 1) {
    std::vector<std::byte> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = pattern_byte(i, seed);
    return v;
}

// Creates an empty file of `size` bytes that does not occupy disk space where the file system supports it.  Returns false if it cannot.
inline bool make_sparse_file(const fs::path& p, uint64_t size) {
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD returned = 0;
    bool ok = DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != 0;
    LARGE_INTEGER end;
    end.QuadPart = static_cast<LONGLONG>(size);
    ok = ok && SetFilePointerEx(h, end, nullptr, FILE_BEGIN) && SetEndOfFile(h);
    CloseHandle(h);
    return ok;
#else
    if (!std::ofstream(p, std::ios::binary | std::ios::trunc).good()) return false;
    return ::truncate(p.c_str(), static_cast<off_t>(size)) == 0;  // POSIX file systems make this a sparse file
#endif
}

// Writes bytes at an absolute offset into an existing file (for the sparse test).
inline bool write_at(const fs::path& p, uint64_t offset, std::span<const std::byte> data) {
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER pos;
    pos.QuadPart = static_cast<LONGLONG>(offset);
    DWORD written = 0;
    const bool ok = SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) &&
                    WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
    CloseHandle(h);
    return ok;
#else
    std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(static_cast<std::streamoff>(offset));
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return f.good();
#endif
}

}  // namespace testsupport
