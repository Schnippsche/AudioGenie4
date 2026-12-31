// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The directories on which the file system tests run (environment variable AG4_TEST_DIRS, separated by ';'), a scoped test directory,
// the name of the file system of a directory, and a helper that runs another program.

#include "support/tempdir.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/mount.h>
#include <sys/param.h>
#else
#include <sys/statfs.h>
#endif
extern char** environ;
#endif

namespace testsupport {

struct Root {
    std::string label;
    fs::path path;
};

inline std::string env_var(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return {};
    std::string result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

inline std::vector<Root> matrix_roots() {
    std::vector<Root> roots;
    const std::string all = env_var("AG4_TEST_DIRS");
    size_t pos = 0;
    while (pos < all.size()) {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(pos, end - pos);
        if (!item.empty()) roots.push_back({item, fs::path(item)});
        pos = end + 1;
    }
    if (roots.empty()) roots.push_back({"temp", fs::temp_directory_path()});
    return roots;
}

// A directory below a root that is removed with everything in it.
class ScopedDir {
public:
    explicit ScopedDir(const Root& root) {
        static std::atomic<unsigned> counter{0};
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = root.path / ("ag4-test-" + process_id() + "-" + std::to_string(ticks) + "-" + std::to_string(counter++));
        fs::create_directories(path_);
    }
    ~ScopedDir() { remove_tree(path_); }
    ScopedDir(const ScopedDir&) = delete;
    ScopedDir& operator=(const ScopedDir&) = delete;
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

inline std::string fs_name(const fs::path& dir) {
#ifdef _WIN32
    const fs::path absolute = fs::absolute(dir);
    const std::wstring root = absolute.root_path().wstring();
    wchar_t name[MAX_PATH + 1] = {};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, name, MAX_PATH)) return "unknown";
    std::string result;  // the names are ASCII
    for (const wchar_t* p = name; *p; ++p) result += static_cast<char>(*p);
    return result;
#elif defined(__APPLE__)
    struct statfs info {};
    if (::statfs(dir.c_str(), &info) != 0) return "unknown";
    return info.f_fstypename;  // apfs, hfs, exfat, msdos, ...
#else
    struct statfs info {};
    if (::statfs(dir.c_str(), &info) != 0) return "unknown";
    switch (static_cast<unsigned long>(info.f_type)) {
        case 0xEF53: return "ext4";
        case 0x01021994: return "tmpfs";
        case 0x4d44: return "vfat";
        case 0x58465342: return "xfs";
        case 0x01021997: return "9p";
        case 0x9123683E: return "btrfs";
        case 0x2011BAB0: return "exfat";
        case 0x6969: return "nfs";
        case 0x794c7630: return "overlay";
        default: return "unknown";
    }
#endif
}

#ifndef _WIN32
// The calls whose signature or field name differs between Linux and macOS.
inline int set_xattr(const char* path, const char* name, const void* value, size_t size) {
#ifdef __APPLE__
    return ::setxattr(path, name, value, size, 0, 0);
#else
    return ::setxattr(path, name, value, size, 0);
#endif
}

inline ssize_t get_xattr(const char* path, const char* name, void* value, size_t size) {
#ifdef __APPLE__
    return ::getxattr(path, name, value, size, 0, 0);
#else
    return ::getxattr(path, name, value, size);
#endif
}

inline timespec mtime_spec(const struct stat& st) {
#ifdef __APPLE__
    return st.st_mtimespec;
#else
    return st.st_mtim;
#endif
}
#endif

inline std::string label_of(const Root& root) {
    return root.label + " (" + fs_name(root.path) + ")";
}

// A fact about a file system that the tests found; it goes to stderr so that it is visible also when every test passes.
inline void note_finding(const std::string& text) {
    std::fprintf(stderr, "[finding] %s\n", text.c_str());
}

// Starts a program, waits for it and returns its exit code (-1 if it could not be started).
inline int run_process(const std::string& exe, const std::vector<std::string>& args) {
#ifdef _WIN32
    std::string command = "\"" + exe + "\"";
    for (const std::string& a : args) command += " \"" + a + "\"";
    STARTUPINFOA startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION info{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) return -1;
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    return static_cast<int>(code);
#else
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(exe.c_str()));
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (::posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv.data(), environ) != 0) return -1;
    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

}  // namespace testsupport
