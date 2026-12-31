# SPDX-License-Identifier: LGPL-2.1-or-later
"""Writes the constants, structures and function declarations of include/ag4/ag4.h into the bindings.

Each binding is one source file for the user.  The part between the lines with AG4-GENERATED-BEGIN and AG4-GENERATED-END comes from this script, the rest is written by hand.

    py bindings/generate.py            writes the generated parts again (after a change of ag4.h)
    py bindings/generate.py --check    changes nothing; exit code 1 when a file is not up to date
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
HEADER = os.path.join(HERE, "..", "include", "ag4", "ag4.h")
DEF = os.path.join(HERE, "..", "src", "abi", "ag4.def")


# ---- the header ------------------------------------------------------------------------------------------------------

def parse():
    with open(HEADER, encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"^\s*#(?:.*\\\n)*.*$", "", text, flags=re.M)   # the preprocessor lines
    constants = []
    for body in re.findall(r"\benum\s*\{(.*?)\}", text, re.S):
        for entry in filter(None, (e.strip() for e in body.split(","))):
            name, value = (s.strip() for s in entry.split("="))
            constants.append((name, int(value)))
    structs = []
    for body, name in re.findall(r"typedef struct \{(.*?)\}\s*(\w+);", text, re.S):
        fields = []
        for line in filter(None, (s.strip() for s in body.split(";"))):
            callback = re.match(r"[\w ]+\(AG4_CALL \*(\w+)\)", line)
            if callback:
                fields.append((callback[1], "pointer"))
                continue
            ctype, field = re.match(r"(.*?)(\w+)$", line, re.S).groups()
            ctype = " ".join(ctype.split())
            kind = {"int32_t": "i32", "int64_t": "i64"}.get(ctype)
            if kind is None:
                if "*" not in ctype and ctype != "ag4_progress_fn":
                    raise SystemExit("unknown type of a field: " + line)
                kind = "pointer"
            fields.append((field, kind))
        structs.append((name, fields))
    functions = []
    for ret, name, params in re.findall(r"AG4_API\s+(.*?)\s*AG4_CALL\s+(\w+)\((.*?)\);", text, re.S):
        plist = []
        if params.strip() != "void":
            for p in params.split(","):
                ctype, pname = re.match(r"(.*?)(\w+)$", " ".join(p.split())).groups()
                plist.append((pname, kind_of(ctype.replace(" ", ""), pname, [s for s, _ in structs])))
        functions.append((name, {"constchar*": "cstr", "ag4_status": "i32", "int32_t": "i32", "void": "void"}[ret.replace(" ", "")], plist))
    exports = set(re.findall(r"^\s+(ag4_\w+)", open(DEF, encoding="utf-8").read(), re.M))
    if exports != {n for n, _, _ in functions}:
        raise SystemExit("the functions read from ag4.h are not those of ag4.def: %s" % sorted(exports ^ {n for n, _, _ in functions}))
    return constants, structs, functions


def kind_of(c, name, structs):
    """What a parameter is, apart from its C type: an int64_t * is a list of IDs or one value."""
    simple = {"int32_t": "i32", "ag4_status": "i32", "int64_t": "i64", "constchar*": "text", "constuint16_t*": "text16", "char*": "buffer", "constuint8_t*": "bytes",
              "uint8_t*": "buffer", "int32_t*": "out_i32", "void*": "pointer", "ag4_log_fn": "pointer", "constag4_error*": "error", "ag4_error*": "error",
              "constag4_file*": "file", "ag4_file*": "file", "constag4_config*": "config", "ag4_config*": "config", "ag4_error**": "out_handle", "ag4_config**": "out_handle",
              "ag4_status*": "list_i32", "constchar*const*": "list_pointer", "constag4_call_options*": "options"}
    if c == "int64_t*":
        return "list_i64" if name.endswith("_ids") or name == "pairs" else "out_i64"
    if c == "ag4_file**":
        return "list_pointer" if name == "files" else "out_handle"
    if c in simple:
        return simple[c]
    if c.endswith("*") and c[:-1] in structs:
        return "struct:" + c[:-1]
    raise SystemExit("unknown type of a parameter: %s %s" % (c, name))


def pascal(name):
    return "".join(w[:1].upper() + w[1:] for w in name.split("_"))


def camel(name):
    p = pascal(name)
    return p[:1].lower() + p[1:]


def struct_name(name):
    """ag4_audio_properties -> AudioProperties"""
    return pascal(name[4:])


# ---- one function per language ------------------------------------------------------------------------------------------

def csharp(constants, structs, functions):
    out = ["    /// <summary>The constants of ag4.h without the prefix AG4_.</summary>", "    public static class Ag4", "    {"]
    out += ["        public const int %s = %d;" % (n[4:], v) for n, v in constants]
    out += ["    }", ""]
    for name, fields in structs:
        if name == "ag4_io":
            continue
        kind = "class" if name == "ag4_call_options" else "struct"
        out += ["    [StructLayout(LayoutKind.Sequential)]", "    public %s %s" % (kind, struct_name(name)), "    {"]
        out += ["        public %s %s;" % ({"i32": "int", "i64": "long", "pointer": "IntPtr"}[k], pascal(f)) for f, k in fields]
        out += ["    }", ""]
    types = {"i32": "int", "i64": "long", "text": "byte[]", "buffer": "[In, Out] byte[]", "bytes": "byte[]", "out_i32": "out int", "out_i64": "out long", "pointer": "IntPtr", "error": "IntPtr",
             "file": "FileHandle", "config": "ConfigHandle", "out_handle": "out IntPtr", "list_i32": "[In, Out] int[]", "list_i64": "[In, Out] long[]", "list_pointer": "[In, Out] IntPtr[]",
             "options": "CallOptions", "text16": "[MarshalAs(UnmanagedType.LPWStr)] string"}
    out += ["    /// <summary>The functions of ag4.h.  Text is UTF-8 with a terminating zero.</summary>", "    public static class Native", "    {", '        private const string Dll = "ag4";', ""]
    for name, ret, params in functions:
        plist = ", ".join("%s %s" % ("ref " + struct_name(k[7:]) if k.startswith("struct:") else types[k], {"out": "result"}.get(n, camel(n))) for n, k in params)
        out += ["        [DllImport(Dll, ExactSpelling = true)]", "        public static extern %s %s(%s);" % ({"i32": "int", "void": "void", "cstr": "IntPtr"}[ret], name, plist)]
    return out + ["    }"]


def vbnet(constants, structs, functions):
    out = ["    ''' <summary>The constants of ag4.h without the prefix AG4_.</summary>", "    Public NotInheritable Class Ag4", "        Private Sub New()", "        End Sub"]
    out += ["        Public Const %s As Integer = %d" % (n[4:], v) for n, v in constants]
    out += ["    End Class", ""]
    for name, fields in structs:
        if name == "ag4_io":
            continue
        kind = "Class" if name == "ag4_call_options" else "Structure"
        out += ["    <StructLayout(LayoutKind.Sequential)>", "    Public %s %s" % (kind, struct_name(name))]
        out += ["        Public [%s] As %s" % (pascal(f), {"i32": "Integer", "i64": "Long", "pointer": "IntPtr"}[k]) for f, k in fields]
        out += ["    End " + kind, ""]
    types = {"i32": "ByVal {} As Integer", "i64": "ByVal {} As Long", "text": "ByVal {} As Byte()", "buffer": "<[In], Out> ByVal {} As Byte()", "bytes": "ByVal {} As Byte()",
             "out_i32": "ByRef {} As Integer", "out_i64": "ByRef {} As Long", "pointer": "ByVal {} As IntPtr", "error": "ByVal {} As IntPtr", "file": "ByVal {} As FileHandle",
             "config": "ByVal {} As ConfigHandle", "out_handle": "ByRef {} As IntPtr", "list_i32": "<[In], Out> ByVal {} As Integer()", "list_i64": "<[In], Out> ByVal {} As Long()",
             "list_pointer": "<[In], Out> ByVal {} As IntPtr()", "options": "ByVal {} As CallOptions", "text16": "<MarshalAs(UnmanagedType.LPWStr)> ByVal {} As String"}
    out += ["    ''' <summary>The functions of ag4.h.  Text is UTF-8 with a terminating zero.</summary>", "    Public NotInheritable Class Native", "        Private Sub New()", "        End Sub", '        Private Const Dll As String = "ag4"', ""]
    for name, ret, params in functions:
        plist = ", ".join(("ByRef {} As " + struct_name(k[7:]) if k.startswith("struct:") else types[k]).format("[%s]" % ("result" if n == "out" else camel(n))) for n, k in params)
        out.append("        <DllImport(Dll, ExactSpelling:=True)>")
        if ret == "void":
            out += ["        Public Shared Sub %s(%s)" % (name, plist), "        End Sub"]
        else:
            out += ["        Public Shared Function %s(%s) As %s" % (name, plist, {"i32": "Integer", "cstr": "IntPtr"}[ret]), "        End Function"]
    return out + ["    End Class"]


def python(constants, structs, functions):
    out = ["# The constants of ag4.h without the prefix AG4_."]
    out += ["%s = %d" % (n[4:], v) for n, v in constants]
    out += ["", ""]
    for name, fields in structs:
        out += ["class %s(Structure):" % struct_name(name), "    _fields_ = ["]
        out += ['        ("%s", %s),' % (f, {"i32": "c_int32", "i64": "c_int64", "pointer": "c_void_p"}[k]) for f, k in fields]
        out += ["    ]", "", ""]
    types = {"i32": "c_int32", "i64": "c_int64", "text": "c_char_p", "text16": "c_void_p", "buffer": "c_void_p", "bytes": "c_char_p", "out_i32": "POINTER(c_int32)", "out_i64": "POINTER(c_int64)",
             "pointer": "c_void_p", "error": "c_void_p", "file": "c_void_p", "config": "c_void_p", "out_handle": "POINTER(c_void_p)", "list_i32": "POINTER(c_int32)", "list_i64": "POINTER(c_int64)",
             "options": "POINTER(CallOptions)"}
    out += ["# The functions of ag4.h: name, result, parameters.", "_FUNCTIONS = ["]
    for name, ret, params in functions:
        plist = ["POINTER(%s)" % struct_name(k[7:]) if k.startswith("struct:") else "POINTER(c_char_p)" if n == "paths_utf8" else "POINTER(c_void_p)" if k == "list_pointer" else types[k] for n, k in params]
        out.append('    ("%s", %s, [%s]),' % (name, {"i32": "c_int32", "void": "None", "cstr": "c_char_p"}[ret], ", ".join(plist)))
    return out + ["]"]


def java(constants, structs, functions):
    out = ["    /** The constants of ag4.h without the prefix AG4_. */", "    public static final class Ag4 {", "        private Ag4() { }"]
    out += ["        public static final int %s = %d;" % (n[4:], v) for n, v in constants]
    out += ["    }", ""]
    for name, fields in structs:
        if name == "ag4_io":
            continue
        out += ["    @Structure.FieldOrder({%s})" % ", ".join('"%s"' % camel(f) for f, _ in fields), "    public static class %s extends Structure {" % struct_name(name)]
        out += ["        public %s %s;" % ({"i32": "int", "i64": "long", "pointer": "Pointer"}[k], camel(f)) for f, k in fields]
        out += ["        public %s() { structSize = size(); }" % struct_name(name), "    }", ""]
    types = {"i32": "int", "i64": "long", "text": "byte[]", "text16": "char[]", "buffer": "byte[]", "bytes": "byte[]", "out_i32": "IntByReference", "out_i64": "LongByReference", "pointer": "Pointer",
             "error": "Pointer", "file": "Pointer", "config": "Pointer", "out_handle": "PointerByReference", "list_i32": "int[]", "list_i64": "long[]", "list_pointer": "Pointer[]", "options": "CallOptions"}
    out += ["    /** The functions of ag4.h.  Text is UTF-8 with a terminating zero. */", "    public interface Api extends Library {"]
    for name, ret, params in functions:
        plist = ", ".join("%s %s" % (struct_name(k[7:]) if k.startswith("struct:") else "Pointer" if n == "files" else types[k], camel(n)) for n, k in params)
        out.append("        %s %s(%s);" % ({"i32": "int", "void": "void", "cstr": "Pointer"}[ret], name, plist))
    return out + ["    }"]


def delphi(constants, structs, functions):
    reserved = {"type", "out", "file", "index", "name", "end", "begin", "position"}
    esc = lambda n: n + "_" if n in reserved else n
    out = ["const"] + ["  %s = %d;" % c for c in constants] + ["", "type", "  PAg4Handle = ^Pointer;"]
    for name, fields in structs:
        t = "TAg4" + struct_name(name)
        out += ["  P%s = ^%s;" % (t[1:], t), "  %s = record" % t]
        out += ["    %s: %s;" % (esc(f), {"i32": "Integer", "i64": "Int64", "pointer": "Pointer"}[k]) for f, k in fields]
        out += ["  end;"]
    types = {"i32": "Integer", "i64": "Int64", "text": "PAnsiChar", "text16": "PWideChar", "buffer": "Pointer", "bytes": "Pointer", "out_i32": "PInteger", "out_i64": "PInt64", "pointer": "Pointer",
             "error": "Pointer", "file": "Pointer", "config": "Pointer", "out_handle": "PAg4Handle", "list_i32": "PInteger", "list_i64": "PInt64", "list_pointer": "PAg4Handle", "options": "PAg4CallOptions"}
    out += ["", "{ The functions of ag4.h. Text is UTF-8 with a terminating zero. }"]
    for name, ret, params in functions:
        plist = "; ".join("%s: %s" % (esc(n), "PAg4" + struct_name(k[7:]) if k.startswith("struct:") else types[k]) for n, k in params)
        plist = "(%s)" % plist if plist else ""
        head = "procedure %s%s;" % (name, plist) if ret == "void" else "function %s%s: %s;" % (name, plist, {"i32": "Integer", "cstr": "PAnsiChar"}[ret])
        out.append(head + " {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;")
    return out


def vb6(constants, structs, functions):
    reserved = {"type", "option", "file", "err", "name", "position", "out"}
    esc = lambda n: n + "_" if n in reserved else n
    out = ["Public Const %s As Long = %d" % c for c in constants] + [""]
    for name, fields in structs:
        out.append("Public Type Ag4" + struct_name(name))
        out += ["    %s As %s" % (esc(f), "Currency" if k == "i64" else "Long") for f, k in fields]
        out += ["End Type", ""]
    out += ["' The functions of ag4.h.  Text and buffers are addresses (VarPtr); a 64-bit number is a Currency (the number / 10000)."]
    for name, ret, params in functions:
        plist = []
        for n, k in params:
            if k.startswith("struct:"):
                plist.append("ByRef %s As Ag4%s" % (esc(n), struct_name(k[7:])))
            else:
                plist.append({"i64": "ByVal %s As Currency", "out_i32": "ByRef %s As Long", "out_i64": "ByRef %s As Currency", "out_handle": "ByRef %s As Long"}.get(k, "ByVal %s As Long") % esc(n))
        out.append('Public Declare %s %s Lib "ag4.dll" (%s)%s' % ("Sub" if ret == "void" else "Function", name, ", ".join(plist), "" if ret == "void" else " As Long"))
    return out


def xprofan(constants, structs, functions):
    out = ["DEF &%s %s" % (n, v if v >= 0 else "$%08X" % (v & 0xFFFFFFFF)) for n, v in constants]
    out += ["", "' The functions of ag4.h with their parameters.  ImportDLL makes them available.  &: a number or an address; lo&, hi&: the two halves of a 64-bit number."]
    for name, _, params in functions:
        out.append("' %s(%s)" % (name, ", ".join("%s_lo&, %s_hi&" % (n, n) if k == "i64" else n + "&" for n, k in params)))
    out += ["", "' The structures of ag4.h: the byte positions of their fields in a 32-bit program."]
    for name, fields in structs:
        at = 0
        parts = []
        for f, k in fields:
            parts.append("%s %d" % (f, at))
            at += 8 if k == "i64" else 4
        out.append("' %s (%d bytes): %s" % (name, at, ", ".join(parts)))
    return out


FILES = [("csharp/AudioGenie4.cs", csharp), ("vbnet/AudioGenie4.vb", vbnet), ("python/audiogenie4.py", python), ("java/audiogenie4/AudioGenie4.java", java), ("delphi/AudioGenie4.pas", delphi),
         ("vb6/modAudioGenie4.bas", vb6), ("xprofan/AudioGenie4.inc", xprofan)]


def main():
    check = "--check" in sys.argv[1:]
    model = parse()
    stale = 0
    for name, emit in FILES:
        path = os.path.join(HERE, *name.split("/"))
        with open(path, "rb") as f:
            old = f.read().decode("utf-8")
        eol = "\r\n" if "\r\n" in old else "\n"
        lines = old.replace("\r\n", "\n").split("\n")
        begin = [i for i, l in enumerate(lines) if "AG4-GENERATED-BEGIN" in l]
        end = [i for i, l in enumerate(lines) if "AG4-GENERATED-END" in l]
        if len(begin) != 1 or len(end) != 1 or begin[0] > end[0]:
            raise SystemExit(name + ": the marker lines are missing")
        new = eol.join(lines[:begin[0] + 1] + emit(*model) + lines[end[0]:])
        if new == old:
            print("ok      " + name)
        elif check:
            print("STALE   " + name + "   (run bindings/generate.py)")
            stale += 1
        else:
            with open(path, "wb") as f:
                f.write(new.encode("utf-8"))
            print("written " + name)
    print("%d constants, %d structures, %d functions" % tuple(len(x) for x in model))
    return 1 if stale else 0


if __name__ == "__main__":
    sys.exit(main())
