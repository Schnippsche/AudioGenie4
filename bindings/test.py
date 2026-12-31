# SPDX-License-Identifier: LGPL-2.1-or-later
"""Checks the bindings: the generated parts are up to date, and the example of each binding prints the lines of example-output.txt.

    py bindings/test.py <ag4.dll or libag4.so>

Prints PASS, FAIL or SKIP (reason) per binding; the exit code is the number of FAILs.  Runs what the machine has:
  Python   the interpreter that runs this script (it must have the architecture of the library)
  C#, VB   Windows PowerShell of the architecture of the library, compiled in memory
  Java     javac and java of the PATH (or JAVA_HOME), JNA from the environment variable JNA_JAR; 64-bit only
  Delphi   Free Pascal (fpc) on Linux
VB6 and XProfan are not run: there are no free compilers.  Their declarations come from the same generator as the others.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "..", "tests", "data")
WINDOWS = os.name == "nt"


def bits(library):
    """32 or 64, from the header of the PE, ELF or Mach-O file."""
    with open(library, "rb") as f:
        head = f.read(4096)
    if head[:2] == b"MZ":
        pe = struct.unpack_from("<I", head, 60)[0]
        return 32 if struct.unpack_from("<H", head, pe + 4)[0] == 0x14C else 64
    return 32 if head[:5] == b"\x7fELF\x01" else 64


def main():
    library = os.path.abspath(sys.argv[1])
    directory, size = os.path.dirname(library), bits(library)
    with open(os.path.join(HERE, "example-output.txt"), encoding="utf-8") as f:
        expected = f.read()
    work = tempfile.mkdtemp(prefix="ag4-bindings-")
    image = os.path.abspath(os.path.join(DATA, "images", "cover_64x64.jpg"))
    failed = 0

    def step(name, build, command, env=None):
        nonlocal failed
        audio = os.path.join(work, name.replace("#", "s") + ".mp3")
        shutil.copyfile(os.path.join(DATA, "mp3", "tagged.mp3"), audio)
        env = dict(os.environ, **(env or {}))
        for c in ([build] if build else []) + [command + ([audio, image] if command else [])]:
            r = subprocess.run(c, env=env, cwd=work, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
            if r.returncode:
                break
        text = r.stdout.decode("utf-8", "replace").replace("\r\n", "\n").lstrip("\ufeff")
        if r.returncode == 0 and text == expected:
            print("PASS %s" % name)
        else:
            failed += 1
            print("FAIL %s: exit code %d\n%s\n%s" % (name, r.returncode, text[-1500:], r.stderr.decode("utf-8", "replace")[-1500:]))

    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "generate.py"), "--check"], stdout=subprocess.PIPE)
    print("PASS generated parts" if r.returncode == 0 else "FAIL generated parts\n" + r.stdout.decode())
    failed += r.returncode != 0

    if struct.calcsize("P") * 8 == size:
        step("python", None, [sys.executable, "-B", os.path.join(HERE, "python", "example.py")], {"AG4_LIBRARY": library})
    else:
        print("SKIP python: this interpreter does not have the architecture of the library")

    if WINDOWS:
        system = "SysWOW64" if size == 32 else "System32"
        shell = [os.path.join(os.environ["SystemRoot"], system, "WindowsPowerShell", "v1.0", "powershell.exe"), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(HERE, "run_net.ps1")]
        step("c#", None, shell + ["CSharp", directory])
        step("vb.net", None, shell + ["VisualBasic", directory])
    else:
        print("SKIP c#, vb.net: run on Windows")

    home = os.environ.get("JAVA_HOME")
    javac, java = (shutil.which(n, path=os.path.join(home, "bin") if home else None) for n in ("javac", "java"))
    jna = os.environ.get("JNA_JAR")
    if size != 64 or not javac or not java or not jna:
        print("SKIP java: " + ("64-bit only" if size != 64 else "no JDK" if not javac or not java else "JNA_JAR is not set"))
    else:
        sources = [os.path.join(HERE, "java", "audiogenie4", "AudioGenie4.java"), os.path.join(HERE, "java", "Example.java")]
        step("java", [javac, "-Xlint:all,-options", "-Werror", "--release", "8", "-encoding", "UTF-8", "-cp", jna, "-d", work] + sources,
             [java, "-cp", work + os.pathsep + jna, "-Djna.library.path=" + directory, "Example"])

    if WINDOWS or not shutil.which("fpc"):
        print("SKIP delphi: " + ("Free Pascal runs on Linux" if WINDOWS else "no Free Pascal (fpc)"))
    else:
        step("delphi", ["fpc", "-v0", "-Fl" + directory, "-FU" + work, "-FE" + work, "-Fu" + os.path.join(HERE, "delphi"), os.path.join(HERE, "delphi", "Example.dpr")],
             [os.path.join(work, "Example")], {"LD_LIBRARY_PATH": directory})
    print("SKIP vb6, xprofan: no compiler; their declarations are generated like the others")
    shutil.rmtree(work, ignore_errors=True)
    return failed


if __name__ == "__main__":
    sys.exit(main())
