# SPDX-License-Identifier: LGPL-2.1-or-later
# Makes a virtual disk with a file system for the file system tests (CI, Windows runners; plan M1.8, Task 6) and prints the directory for the tests.
# Usage: powershell -NoProfile -File ci-make-vhd.ps1 -FileSystem <ntfs|fat32|exfat|refs> [-SizeMiB 512]      ReFS needs at least 4096 (second probe)
#        powershell -NoProfile -File ci-make-vhd.ps1 -FileSystem <fs> -Detach
param(
    [Parameter(Mandatory = $true)][ValidateSet('ntfs', 'fat32', 'exfat', 'refs')][string]$FileSystem,
    [int]$SizeMiB = 0,
    [switch]$Detach
)
$ErrorActionPreference = 'Stop'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;" + $env:PATH
$temp = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$vhd = Join-Path $temp "ag4-$FileSystem.vhd"
$label = "AG4$($FileSystem.ToUpper())"
if ($Detach) {
    $script = Join-Path $temp "detach-$FileSystem.txt"
    @("select vdisk file=`"$vhd`"", 'detach vdisk') | Set-Content -Encoding ascii $script
    diskpart /s $script | Out-Null
    exit 0
}
if ($SizeMiB -eq 0) { $SizeMiB = if ($FileSystem -eq 'refs') { 4096 } else { 512 } }
$script = Join-Path $temp "create-$FileSystem.txt"
@("create vdisk file=`"$vhd`" maximum=$SizeMiB type=expandable", 'attach vdisk', 'create partition primary', "format fs=$FileSystem quick label=$label", 'assign') | Set-Content -Encoding ascii $script
$output = (diskpart /s $script 2>&1 | Out-String) -replace '\s+', ' '
$volume = Get-Volume | Where-Object FileSystemLabel -eq $label | Select-Object -First 1
if (-not $volume -or -not $volume.DriveLetter) {
    [Console]::Error.WriteLine("ci-make-vhd: no volume for $FileSystem; diskpart said: $output")
    exit 1
}
[Console]::Error.WriteLine("ci-make-vhd: $($volume.DriveLetter): is $($volume.FileSystemType)")
$root = "$($volume.DriveLetter):\ag4-roots"
New-Item -ItemType Directory -Force -Path $root | Out-Null
Write-Output $root
