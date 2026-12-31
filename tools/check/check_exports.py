# SPDX-License-Identifier: LGPL-2.1-or-later
"""Checks that include/ag4/ag4.h and src/abi/ag4.def name the same exported functions.

Usage: python -I check_exports.py <ag4.h> <ag4.def>
"""
import re
import sys


def header_functions(path):
    text = open(path, encoding="utf-8").read()
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return set(re.findall(r"\bAG4_API\b[^;(]*?\bAG4_CALL\s+(\w+)\s*\(", text))


def def_functions(path):
    names = set()
    in_exports = False
    for line in open(path, encoding="utf-8"):
        line = line.split(";")[0].strip()
        if not line:
            continue
        if line.upper() == "EXPORTS":
            in_exports = True
        elif in_exports:
            names.add(line.split()[0])
    return names


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    in_header = header_functions(sys.argv[1])
    in_def = def_functions(sys.argv[2])
    ok = True
    for name in sorted(in_header - in_def):
        print(f"declared in the header but missing in the .def: {name}")
        ok = False
    for name in sorted(in_def - in_header):
        print(f"listed in the .def but not declared in the header: {name}")
        ok = False
    if not in_header:
        print("no functions found in the header")
        ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
