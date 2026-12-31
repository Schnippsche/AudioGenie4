# SPDX-License-Identifier: LGPL-2.1-or-later
# Compiles a .NET binding with its example in memory (no new executable, which an antivirus program may stop) and runs it.  Used by test.py.
# Usage: powershell -NoProfile -File run_net.ps1 <CSharp|VisualBasic> <directory of ag4.dll> <audio file> <image file>
param([string]$Language, [string]$Directory, [string]$Audio, [string]$Image)
$ErrorActionPreference = 'Stop'
$env:PATH = $Directory + ';' + $env:PATH
$parameters = New-Object System.CodeDom.Compiler.CompilerParameters
$parameters.GenerateInMemory = $true
$parameters.TreatWarningsAsErrors = $true
foreach ($a in 'System.dll', 'System.Core.dll') { [void]$parameters.ReferencedAssemblies.Add($a) }
if ($Language -eq 'CSharp') { $provider = New-Object Microsoft.CSharp.CSharpCodeProvider; $files = 'csharp\AudioGenie4.cs', 'csharp\Example.cs' }
else { $provider = New-Object Microsoft.VisualBasic.VBCodeProvider; $files = 'vbnet\AudioGenie4.vb', 'vbnet\Example.vb'; $parameters.CompilerOptions = '/imports:Microsoft.VisualBasic' }
$sources = $files | ForEach-Object { [IO.File]::ReadAllText((Join-Path $PSScriptRoot $_), [Text.Encoding]::UTF8) }
$result = $provider.CompileAssemblyFromSource($parameters, [string[]]$sources)
if ($result.Errors.Count) { $result.Errors | Select-Object -First 15 | ForEach-Object { [Console]::Error.WriteLine($_.ToString()) }; exit 1 }
exit $result.CompiledAssembly.GetType('Example').GetMethod('Main').Invoke($null, @(, [string[]]@($Audio, $Image)))
