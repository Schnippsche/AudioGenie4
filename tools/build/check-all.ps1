# SPDX-License-Identifier: LGPL-2.1-or-later
# Everything the project checks, one step after the other, one table (plan M1.8, Task 4).  Usage: tools\build\check-all.bat [-Quick] [-Only <regex>] [-NoLinux] [-Docker]
#   -Quick          the check after each part of a step: the whole suite on x64, x86 (Debug) and Linux with clang, nothing else
#   -Only <regex>   runs only the steps whose name matches (for example -Only 'x64 debug' or -Only 'linux')
#   -NoLinux        leaves out the steps that need WSL
#   -Docker         adds the release build and tests on big-endian Linux (s390x under QEMU in Docker; from scratch about 22 minutes, then only what changed is compiled; at the end of a branch)
# Roots of the file system tests: AG4_CHECK_ROOTS_WIN (x64) and AG4_CHECK_ROOTS_WIN_X86 (default: %TEMP% and every existing <drive>:\ag4-roots; several with ;)
# and AG4_CHECK_ROOTS_LINUX (inside WSL, see matrix-linux.sh).  A root on a drive that is not there is reported as skipped, not as a pass.
# AG4_WSL_HOME: another home directory inside WSL for the build trees (a second checkout needs its own: CMake refuses a tree of another source directory).
# AG4_FUZZ_PARALLEL: the fuzz targets that run at the same time (default 6); AG4_TEST_JOBS: the parts of the suite (default one per processor, at most 8).
# Never two steps at the same time; no step stops the others.  The exit code is the number of FAILs.
param([string]$Only = '', [switch]$NoLinux, [switch]$Docker, [switch]$Quick)
if ($Quick) {
    if ($Only -or $Docker) { Write-Host '-Quick chooses its steps itself: not with -Only or -Docker'; exit 2 }
    $Only = '^build x(64|86) debug|^linux build debug clang'
}
$ErrorActionPreference = 'Continue'
# System tools by their place, not by whatever PATH the caller has.
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0;" + $env:PATH
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$logs = Join-Path $root 'build\check-all'
if (Test-Path $logs) { Remove-Item -Recurse -Force $logs }
New-Item -ItemType Directory -Path $logs | Out-Null
$results = New-Object System.Collections.ArrayList
$script:number = 0

function Quote($path) { '"' + $path + '"' }

# Runs `$command` (a cmd.exe command line) with its output in the log.  `$judge` may turn an exit code 0 into a FAIL.
function Step([string]$name, [string]$command, [scriptblock]$judge = $null) {
    if ($Only -and $name -notmatch $Only) { return }
    $script:number++
    $id = '{0:00}' -f $script:number
    $log = Join-Path $logs ("$id-" + ($name -replace '[^A-Za-z0-9]+', '-').Trim('-') + '.log')
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Write-Host ("[{0}] {1} ..." -f $id, $name) -NoNewline
    & cmd.exe /d /s /c ('"' + $command + ' > ' + (Quote $log) + ' 2>&1"')
    $code = $LASTEXITCODE
    $watch.Stop()
    $text = if (Test-Path $log) { Get-Content -Raw -ErrorAction SilentlyContinue $log } else { '' }
    if ($null -eq $text) { $text = '' }   # Get-Content -Raw of an empty file gives $null
    $result = if ($code -eq 0) { 'PASS' } else { 'FAIL' }
    $note = if ($code -eq 0) { '' } else { "exit code $code" }
    if ($code -eq 0 -and $judge) {
        $verdict = & $judge $text
        if ($verdict) { $result = 'FAIL'; $note = $verdict }
    }
    $skipped = @(([regex]::Matches($text, '(?m)^SKIP[^\r\n]*')) | ForEach-Object { $_.Value.Trim() })
    if ($skipped.Count -gt 0 -and $result -eq 'PASS') { $note = ($skipped -join '; ') }
    [void]$results.Add([pscustomobject]@{ Id = $id; Name = $name; Result = $result; Seconds = [int]$watch.Elapsed.TotalSeconds; Note = $note; Log = $log })
    Write-Host (" {0} ({1}s)" -f $result, [int]$watch.Elapsed.TotalSeconds)
}

function Skip([string]$name, [string]$reason) {
    if ($Only -and $name -notmatch $Only) { return }
    $script:number++
    [void]$results.Add([pscustomobject]@{ Id = ('{0:00}' -f $script:number); Name = $name; Result = 'SKIP'; Seconds = 0; Note = $reason; Log = '' })
    Write-Host ("[{0:00}] {1} ... SKIP ({2})" -f $script:number, $name, $reason)
}

# The roots: those on a drive that is there are used (and made), the others are reported.
function UsableRoots([string]$list, [string]$label) {
    $usable = @()
    foreach ($entry in ($list -split ';' | Where-Object { $_ })) {
        $path = [Environment]::ExpandEnvironmentVariables($entry)
        $drive = Split-Path -Qualifier $path -ErrorAction SilentlyContinue
        if ($drive -and -not (Test-Path ($drive + '\'))) { Skip "$label root $path" "drive $drive is not there"; continue }
        if (-not (Test-Path -LiteralPath $path)) { New-Item -ItemType Directory -Force -Path $path | Out-Null }
        $usable += $path
    }
    return , $usable
}

$bat = Join-Path $root 'tools\build\build.bat'
$callers = Join-Path $root 'tools\build\run-abi-callers.bat'
foreach ($config in 'debug', 'release') {
    foreach ($arch in 'x64', 'x86') {
        Step "build $arch $config (with ctest)" ((Quote $bat) + " $arch $config")
    }
}
$py = Join-Path $env:SystemRoot 'py.exe'
Step 'check_exports (header and .def)' ((Quote $py) + ' -3 -I ' + (Quote (Join-Path $root 'tools\check\check_exports.py')) + ' ' + (Quote (Join-Path $root 'include\ag4\ag4.h')) + ' ' + (Quote (Join-Path $root 'src\abi\ag4.def')))
foreach ($config in 'debug', 'release') {
    foreach ($arch in 'x64', 'x86') {
        Step "abi callers $arch $config" ((Quote $callers) + " $arch $config")
    }
}
# The bindings: the generated parts against ag4.h, and the example of each language (a language whose tools are missing prints SKIP).
foreach ($arch in 'x64', 'x86') {
    Step "bindings $arch release" ((Quote $py) + ' -3 -I ' + (Quote (Join-Path $root 'bindings\test.py')) + ' ' + (Quote (Join-Path $root "build\win-$arch\bin\Release\ag4.dll")))
}
# The synthetic RIFF/AIFF files of the test builder, read with ffprobe (the step prints SKIP when ffprobe is not on the PATH).
Step 'riff builder vs ffprobe' ((Quote (Join-Path $root 'tools\build\riff-selftest.bat')) + ' x64 debug')
# The synthetic FLAC files of the test builder, read with ffprobe and decoded by the reference decoder `flac -t` in WSL (each part prints SKIP when its tool is missing).
Step 'flac builder vs ffprobe and flac' ((Quote (Join-Path $root 'tools\build\flac-selftest.bat')) + ' x64 debug')
# The synthetic MP4/QuickTime/3GP files of the test builder, read with the Python reference, ffprobe/ffmpeg (decoded samples) and mutagen (each part prints SKIP when its tool is missing).
Step 'mp4 builder vs ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\mp4-selftest.bat')) + ' x64 debug')
# The synthetic ASF/WMA files of the test builder, read with the Python reference, ffprobe/ffmpeg (packet bytes) and mutagen (each part prints SKIP when its tool is missing).
Step 'asf builder vs reference, ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\asf-selftest.bat')) + ' x64 debug')
# The synthetic Monkey's Audio files of the test builder, read with the Python reference, ffprobe and mutagen (each part prints SKIP when its tool is missing).
Step 'ape builder vs reference, ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\ape-selftest.bat')) + ' x64 debug')
# The APE tag reference (APEv1 and APEv2, tools\check\ape_tag_reference.py) against mutagen.apev2 in both directions.
Step 'ape tag reference vs mutagen' ((Quote (Join-Path $root 'tools\build\ape-tag-selftest.bat')))
# The whole file after a save in Monkey's Audio and WavPack files (step 7a).
Step 'around audio reference vs mutagen' ((Quote (Join-Path $root 'tools\build\around-audio-selftest.bat')))
# The TTA reference against files made by FFmpeg, ffprobe and mutagen (each part prints SKIP when its tool is missing).
Step 'tta reference vs ffmpeg and mutagen' ((Quote (Join-Path $root 'tools\build\tta-selftest.bat')))
# The Musepack reference against the Musepack tools, ffprobe and mutagen (each part prints SKIP when its tool is missing).
Step 'musepack reference vs ffmpeg and mutagen' ((Quote (Join-Path $root 'tools\build\musepack-selftest.bat')))
Step 'wavpack builder vs reference, ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\wavpack-selftest.bat')) + ' x64 debug')
# The synthetic Ogg files of the test builder, read with the Python reference, ffprobe and mutagen (each part prints SKIP when its tool is missing).
Step 'ogg builder vs reference, ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\ogg-selftest.bat')) + ' x64 debug')
# The synthetic AAC (ADTS and ADIF) files of the test builder, read with the Python reference, ffprobe and mutagen (each part prints SKIP when its tool is missing).
Step 'aac builder vs reference, ffprobe and mutagen' ((Quote (Join-Path $root 'tools\build\aac-selftest.bat')) + ' x64 debug')
# The ID3v2 serializer: tags written by the C++ code read by mutagen, tags written by mutagen or by hand rewritten with an edit (prints SKIP when mutagen is missing).
Step 'id3v2 writer vs mutagen' ((Quote (Join-Path $root 'tools\build\id3v2-write-selftest.bat')) + ' x64 debug')

$tempRoot = $env:TEMP
# A directory ag4-roots on any other drive is used too, if somebody made one there.
$moreRoots = @(Get-PSDrive -PSProvider FileSystem | ForEach-Object { $_.Root + 'ag4-roots' } | Where-Object { Test-Path -LiteralPath $_ })
$rootsWin = if ($env:AG4_CHECK_ROOTS_WIN) { $env:AG4_CHECK_ROOTS_WIN } else { (@($tempRoot) + $moreRoots) -join ';' }
$rootsX86 = if ($env:AG4_CHECK_ROOTS_WIN_X86) { $env:AG4_CHECK_ROOTS_WIN_X86 } else { (@($tempRoot) + $moreRoots) -join ';' }
$matrix = Join-Path $root 'tools\build\test-matrix.bat'
$usableX64 = UsableRoots $rootsWin 'windows'
$usableX86 = UsableRoots $rootsX86 'windows x86'
if ($usableX64.Count -gt 0) { Step 'matrix x64 (file systems)' ((Quote $matrix) + ' x64 ' + (($usableX64 | ForEach-Object { Quote $_ }) -join ' ')) }
if ($usableX86.Count -gt 0) { Step 'matrix x86 (file systems)' ((Quote $matrix) + ' x86 ' + (($usableX86 | ForEach-Object { Quote $_ }) -join ' ')) }
$cleanupRoots = @($usableX64 + $usableX86 | Select-Object -Unique)
Step 'no test directory left behind' ('powershell.exe -NoProfile -ExecutionPolicy Bypass -File ' + (Quote (Join-Path $root 'tools\build\cleanup-leftovers.ps1')) + ' ' + (($cleanupRoots | ForEach-Object { Quote $_ }) -join ' ')) {
    param($text)
    if ($text -match 'removed (\d+) directories' -and [int]$Matches[1] -gt 0) { return "a test left $($Matches[1]) directories behind (removed now, names in the log)" }
    if ($text -match '(\d+) left' -and ($text -split "`n" | Where-Object { $_ -match ': (\d+) left' -and [int]$Matches[1] -gt 0 })) { return 'directories are still there after the cleanup' }
}

# ---- Linux in WSL
$wsl = Join-Path $env:SystemRoot 'System32\wsl.exe'
$distro = if ($env:AG4_WSL_DISTRO) { $env:AG4_WSL_DISTRO } else { 'Ubuntu' }
$linuxOk = (-not $NoLinux) -and (Test-Path $wsl)
$linuxRoot = ''
$linuxEnv = if ($env:AG4_WSL_HOME) { "env HOME=$($env:AG4_WSL_HOME) " } else { '' }
$linuxHome = if ($env:AG4_WSL_HOME) { $env:AG4_WSL_HOME } else { '~' }
if ($linuxOk) {
    $linuxRoot = ((& $wsl -d $distro -- wslpath -a ($root -replace '\\', '/') 2>$null) | Out-String).Trim()
    if (-not $linuxRoot) { $linuxOk = $false }
}
if ($linuxOk) {
    $wslBuild = Join-Path $root 'tools\build\build-wsl.bat'
    foreach ($variant in @('debug', 'release', 'debug asan', 'debug tsan', 'release asan')) {
        Step "linux build $variant (with ctest)" ((Quote $wslBuild) + " $variant")
    }
    Step 'linux build release gcc 13 (as the CI)' ((Quote $wsl) + " -d $distro -- ${linuxEnv}sh $linuxRoot/tools/build/build-linux-gcc13.sh")
    Step 'linux build debug clang (with ctest)' ((Quote $wsl) + " -d $distro -- ${linuxEnv}sh $linuxRoot/tools/build/build-linux-clang.sh")
    Step 'linux fuzz build and seeds (clang)' ((Quote $wsl) + " -d $distro -- ${linuxEnv}sh $linuxRoot/tools/build/build-fuzz.sh")
    $fuzzParallel = if ($env:AG4_FUZZ_PARALLEL) { $env:AG4_FUZZ_PARALLEL } else { '6' }
    Step 'linux fuzz 30 s per target' ((Quote $wsl) + " -d $distro -- ${linuxEnv}env AG4_FUZZ_PARALLEL=$fuzzParallel sh $linuxRoot/tools/build/run-fuzz.sh 30")
    Step 'linux matrix (ext4, tmpfs, 9p)' ((Quote $wsl) + " -d $distro -- ${linuxEnv}sh $linuxRoot/tools/build/matrix-linux.sh")
    foreach ($config in 'debug', 'release') {
        Step "linux abi callers $config" ((Quote $wsl) + " -d $distro -- ${linuxEnv}sh $linuxRoot/tools/build/run-abi-callers.sh $config")
    }
    Step 'linux bindings release' ((Quote $wsl) + " -d $distro -- python3 -I $linuxRoot/bindings/test.py $linuxHome/ag4-build/bin/Release/libag4.so")
} else {
    Skip 'linux (WSL steps)' $(if ($NoLinux) { 'switched off with -NoLinux' } else { "WSL or the distribution '$distro' is not available" })
}

# ---- big-endian Linux: s390x under QEMU in Docker, only with -Docker (the step prints SKIP when docker is not there)
if ($Docker) { Step 'linux s390x big-endian release (QEMU, with tests)' ((Quote (Join-Path $root 'tools\build\build-docker.bat')) + ' release') }
else { Skip 'linux s390x big-endian (QEMU)' 'only with -Docker' }

# ---- the table
Write-Host ''
Write-Host (' #   {0,-44} {1,-6} {2,6}  {3}' -f 'Step', 'Result', 'Time', 'Note')
foreach ($r in $results) {
    Write-Host (' {0}  {1,-44} {2,-6} {3,5}s  {4}' -f $r.Id, $r.Name, $r.Result, $r.Seconds, $r.Note)
}
$fail = @($results | Where-Object Result -eq 'FAIL')
$skip = @($results | Where-Object Result -eq 'SKIP')
$withSkip = @($results | Where-Object { $_.Result -eq 'PASS' -and $_.Note -match 'SKIP' })
Write-Host ''
Write-Host ("{0} steps: {1} PASS, {2} FAIL, {3} SKIP{4}. Logs: {5}" -f $results.Count, @($results | Where-Object Result -eq 'PASS').Count, $fail.Count, $skip.Count, $(if ($withSkip.Count) { " ($($withSkip.Count) PASS with a skipped part)" } else { '' }), $logs)
foreach ($r in $fail) {
    Write-Host ''
    Write-Host ("--- {0} {1}: the last lines of {2}" -f $r.Id, $r.Name, $r.Log)
    Get-Content -Tail 15 -ErrorAction SilentlyContinue $r.Log | ForEach-Object { Write-Host ('    ' + $_) }
}
exit $fail.Count
