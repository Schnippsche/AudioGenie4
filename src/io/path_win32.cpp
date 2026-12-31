// SPDX-License-Identifier: LGPL-2.1-or-later
#include "io/path_win32.hpp"

#include "abi/guard.hpp"
#include "core/utf8.hpp"
#include "io/errors.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cwctype>

namespace ag4 {
namespace {

bool starts_with_nocase(const std::wstring& s, const wchar_t* prefix) {
    size_t i = 0;
    for (; prefix[i]; ++i) {
        if (i >= s.size() || std::towlower(s[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

}  // namespace

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) throw Failure(AG4_INVALID_ARGUMENT, "the path is empty");
    if (utf8.find('\0') != std::string_view::npos) throw Failure(AG4_INVALID_ARGUMENT, "the path contains a NUL character");
    const std::u16string wide = utf8_to_utf16(utf8);
    return std::wstring(wide.begin(), wide.end());
}

bool is_device_path(const std::wstring& absolute) noexcept {
    if (starts_with_nocase(absolute, L"\\\\.\\") || starts_with_nocase(absolute, L"\\??\\")) return true;
    if (starts_with_nocase(absolute, L"\\\\?\\GLOBALROOT") || starts_with_nocase(absolute, L"\\\\?\\Volume{")) return true;
    // \\?\X:  is the volume X, \\?\X:\... is a file on it
    if (absolute.size() == 6 && starts_with_nocase(absolute, L"\\\\?\\") && absolute[5] == L':' && std::iswalpha(absolute[4])) return true;
    return false;
}

std::wstring add_extended_prefix(const std::wstring& absolute) {
    if (starts_with_nocase(absolute, L"\\\\?\\")) return absolute;
    if (starts_with_nocase(absolute, L"\\\\")) return L"\\\\?\\UNC\\" + absolute.substr(2);
    return L"\\\\?\\" + absolute;
}

std::wstring extended_path(std::string_view utf8) {
    const std::wstring wide = utf8_to_wide(utf8);
    DWORD needed = GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr);
    if (needed == 0) throw_win32("cannot make the path absolute", GetLastError());
    std::wstring full(needed, L'\0');
    const DWORD written = GetFullPathNameW(wide.c_str(), needed, full.data(), nullptr);
    if (written == 0 || written >= needed) throw_win32("cannot make the path absolute", GetLastError());
    full.resize(written);
    if (is_device_path(full)) throw Failure(AG4_NOT_REGULAR_FILE, "device paths are not opened");
    return add_extended_prefix(full);
}

}  // namespace ag4
