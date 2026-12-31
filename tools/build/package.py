# SPDX-License-Identifier: LGPL-2.1-or-later
"""Checks a release build of the library and packs it with its header, the bindings and the licences.

    python package.py --version [<tag>]                         prints the version; with a tag (v0.1.0) fails when it is another one
    python package.py --notes                                   prints the chapter of this version in CHANGELOG.md
    python package.py <platform> <library> <output directory> [<import library>]

<platform> is <windows|linux|macos>-<x64|x86|arm64>.  The checks: the architecture, the version, and that the library asks for no newer
system than the README promises (glibc 2.28, macOS 11).  Where this interpreter can load the library, it is asked for its version too.
"""
import ctypes
import os
import re
import struct
import sys
import tarfile
import zipfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
# the newest symbol versions of a system with glibc 2.28 (its libstdc++ is that of gcc 8)
LIMITS = {b"GLIBC": (2, 28), b"GLIBCXX": (3, 4, 25), b"CXXABI": (1, 3, 11)}
MACOS = (11, 0)
MACHINES = {"windows": {0x8664: "x64", 0x14C: "x86", 0xAA64: "arm64"}, "linux": {62: "x64", 183: "arm64"},
            "macos": {0x01000007: "x64", 0x0100000C: "arm64"}}


def read(*path):
    with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
        return f.read()


def version():
    return re.search(r"project\(AudioGenie4 VERSION (\d+\.\d+\.\d+)", read("CMakeLists.txt")).group(1)


def abi_version():
    return int(re.search(r"set\(AG4_ABI_VERSION (\d+)\)", read("CMakeLists.txt")).group(1))


def notes():
    m = re.search(r"^## %s\b[^\n]*\n(.*?)(?=^## |\Z)" % re.escape(version()), read("CHANGELOG.md"), re.M | re.S)
    if not m:
        sys.exit("CHANGELOG.md has no chapter for " + version())
    return m.group(1).strip()


def check(condition, text):
    if not condition:
        sys.exit("FAIL " + text)
    print("ok   " + text)


def check_windows(data):
    pe = struct.unpack_from("<I", data, 60)[0]
    # VS_FIXEDFILEINFO: signature, structure version, then the file version in two words
    at = data.find(struct.pack("<II", 0xFEEF04BD, 0x10000))
    check(at >= 0, "the library has a version resource")
    high, low = struct.unpack_from("<II", data, at + 8)
    found = "%d.%d.%d" % (high >> 16, high & 0xFFFF, low >> 16)
    check(found == version(), "file version %s" % found)
    return struct.unpack_from("<H", data, pe + 4)[0]


def soname(data):
    """The DT_SONAME of a 64-bit little-endian ELF file, or None."""
    offset, = struct.unpack_from("<Q", data, 32)
    size, count = struct.unpack_from("<HH", data, 54)
    # type, flags, offset, virtual address, physical address, size in the file, size in memory, alignment
    segments = [struct.unpack_from("<IIQQQQQQ", data, offset + i * size) for i in range(count)]
    _, _, at, _, _, length, _, _ = next(s for s in segments if s[0] == 2)  # PT_DYNAMIC
    entries = dict(struct.unpack_from("<QQ", data, at + i) for i in range(0, length, 16))
    if 14 not in entries:  # DT_SONAME, an offset in the table at DT_STRTAB (5)
        return None
    start = next(s[2] + entries[5] - s[3] for s in segments if s[0] == 1 and s[3] <= entries[5] < s[3] + s[5]) + entries[14]
    return data[start:data.index(b"\0", start)].decode()


def check_linux(data):
    check(soname(data) == "libag4.so.%d" % abi_version(), "soname %s" % soname(data))
    for name, limit in LIMITS.items():
        used = {tuple(int(n) for n in m.split(b".")) for m in re.findall(rb"\b" + name + rb"_(\d+(?:\.\d+)+)\b", data)}
        newest = max(used, default=(0,))
        check(newest <= limit, "%s %s, at most %s" % (name.decode(), ".".join(map(str, newest)), ".".join(map(str, limit))))
    return struct.unpack_from("<H", data, 18)[0]


def check_macos(data):
    magic, machine, _, _, commands = struct.unpack_from("<5I", data)
    check(magic == 0xFEEDFACF, "a 64-bit Mach-O file of one architecture")
    at, minimum = 32, None
    for _ in range(commands):
        command, size = struct.unpack_from("<II", data, at)
        if command == 0x32:  # LC_BUILD_VERSION: platform, minos
            v = struct.unpack_from("<I", data, at + 12)[0]
            minimum = (v >> 16, v >> 8 & 0xFF)
        at += size
    check(minimum is not None and minimum <= MACOS, "minimum macOS %s, at most %d.%d" % (minimum, *MACOS))
    return machine


def main(platform, library, output, import_library=None):
    system, architecture = platform.split("-")
    with open(library, "rb") as f:
        data = f.read()
    machine = {"windows": check_windows, "linux": check_linux, "macos": check_macos}[system](data)
    check(MACHINES[system].get(machine) == architecture, "architecture " + architecture)
    try:
        api = ctypes.CDLL(os.path.abspath(library))
        loaded = api.ag4_version()
    except OSError as e:
        print("skip loading the library: %s" % e)
    else:
        major, minor, patch = map(int, version().split("."))
        check(loaded == major * 10000 + minor * 100 + patch, "ag4_version() %d" % loaded)
        check(api.ag4_abi_version() == abi_version(), "ag4_abi_version() %d" % abi_version())

    link = os.path.basename(library)  # on Linux libag4.so, a link to the file with the soname
    files = [(library, "lib/" + (soname(data) if system == "linux" else link)), (os.path.join(ROOT, "include", "ag4", "ag4.h"), "include/ag4/ag4.h")]
    if import_library:
        files.append((import_library, "lib/" + os.path.basename(import_library)))
    files += [(os.path.join(ROOT, n), n) for n in ("LICENSE", "THIRD-PARTY-NOTICES.md", "README.md", "CHANGELOG.md")]
    for top in ("bindings", os.path.join("docs", "profiles")):
        for directory, names, found in os.walk(os.path.join(ROOT, top)):
            names[:] = [n for n in names if n != "__pycache__"]
            files += [(os.path.join(directory, n), os.path.relpath(os.path.join(directory, n), ROOT).replace(os.sep, "/")) for n in found]
    files.sort(key=lambda f: f[1])

    name = "AudioGenie4-%s-%s" % (version(), platform)
    os.makedirs(output, exist_ok=True)
    if system == "windows":
        path = os.path.join(output, name + ".zip")
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for source, target in files:
                z.write(source, name + "/" + target)
    else:
        def plain(info):  # nobody's user name in the archive
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mode = 0o755 if "/lib/" in info.name else 0o644
            return info
        path = os.path.join(output, name + ".tar.gz")
        with tarfile.open(path, "w:gz") as t:
            for source, target in files:
                t.add(os.path.realpath(source), name + "/" + target, filter=plain)
            if system == "linux":
                info = tarfile.TarInfo(name + "/lib/" + link)
                info.type, info.linkname, info.mode = tarfile.SYMTYPE, soname(data), 0o777
                t.addfile(info)
    print("%s: %d files, %d bytes" % (path, len(files), os.path.getsize(path)))


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["--version"] and len(a) <= 2:
        if len(a) == 2 and a[1] != "v" + version():
            sys.exit("the tag %s is not v%s, the version in CMakeLists.txt" % (a[1], version()))
        print(version())
    elif a == ["--notes"]:
        print(notes())
    elif len(a) in (3, 4):
        main(*a)
    else:
        sys.exit(__doc__)
