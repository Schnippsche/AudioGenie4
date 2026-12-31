# SPDX-License-Identifier: LGPL-2.1-or-later
# Runs the C# caller of the C ABI (tests\abi\Caller.cs) inside this Windows PowerShell process (64-bit or 32-bit, as started): the source is
# compiled in memory with warnings as errors and its Main is called.  No new executable is written: on the development machine the
# antivirus program stops freshly built executables of this kind.
# Usage: powershell -NoProfile -File run-cs-caller.ps1 <path of ag4.dll> <path of Caller.cs>      The output of the caller goes to stdout.
param([Parameter(Mandatory = $true)][string]$Dll, [Parameter(Mandatory = $true)][string]$Source)
$ErrorActionPreference = 'Stop'
$env:PATH = (Split-Path -Parent $Dll) + ';' + $env:PATH   # LoadLibrary("ag4") finds ag4.dll through the PATH
$parameters = New-Object System.CodeDom.Compiler.CompilerParameters
$parameters.GenerateInMemory = $true
$parameters.TreatWarningsAsErrors = $true
[void]$parameters.ReferencedAssemblies.Add('System.dll')   # System.Diagnostics.Process; mscorlib is always there
Add-Type -TypeDefinition ([IO.File]::ReadAllText($Source)) -CompilerParameters $parameters
exit ([AbiCaller]::Main())
