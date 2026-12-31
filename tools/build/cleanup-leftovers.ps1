# SPDX-License-Identifier: LGPL-2.1-or-later
# Removes the directories ag4-test-* (made by the AG4 tests, which remove them again) directly below the given roots.  A directory that is found
# here was left behind by a test or by an interrupted run.  Files whose ACL was restricted by a test get the inheritance of their directory
# back first; paths above 260 characters need the \\?\ prefix.  Prints "removed N directories" and "<root>: M left" per root.
# Usage: powershell -NoProfile -File cleanup-leftovers.ps1 <root> [<root> ...]
param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Roots)
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;" + $env:PATH
$removed = 0
foreach ($root in $Roots) {
    if (-not (Test-Path -LiteralPath $root)) { continue }
    Get-ChildItem -LiteralPath $root -Directory -Filter 'ag4-test-*' -ErrorAction SilentlyContinue | ForEach-Object {
        Write-Output ('removing ' + $_.FullName)
        icacls ($_.FullName + '\*') /reset /T /C /Q 2>&1 | Out-Null
        cmd.exe /d /c ('rd /s /q "\\?\' + $_.FullName + '"') 2>&1 | Out-Null
        $removed++
    }
}
Write-Output ('removed ' + $removed + ' directories')
foreach ($root in $Roots) {
    if (-not (Test-Path -LiteralPath $root)) { Write-Output ($root + ': not there'); continue }
    $left = @(Get-ChildItem -LiteralPath $root -Directory -Filter 'ag4-test-*' -ErrorAction SilentlyContinue).Count
    Write-Output ($root + ': ' + $left + ' left')
}
