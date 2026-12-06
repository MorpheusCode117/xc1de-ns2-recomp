# SPDX-License-Identifier: GPL-3.0-or-later
# Zips the portable tree that make-package.ps1 wrote and writes SHA256SUMS.txt beside the zip, so it can be copied to
# another PC (or attached to a release) as one file.
#
#   pwsh tools\build\zip-package.ps1 -Package D:\dist\xc1de-package -OutDir D:\dist
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
$Package = (Resolve-Path $Package).Path
if (-not $OutDir) { $OutDir = Split-Path -Parent $Package }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$versionFile = Join-Path $Package 'PAYLOAD-VERSION'
if (-not (Test-Path $versionFile)) { throw "not a package: $Package has no PAYLOAD-VERSION" }
$version = (Get-Content -LiteralPath $versionFile -Raw).Trim()
$zip = Join-Path $OutDir ("XC1DE-package-dist-$version.zip")
if (Test-Path $zip) { Remove-Item $zip -Force }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($Package, $zip, [IO.Compression.CompressionLevel]::Optimal, $false)
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLower()
$sums = Join-Path $OutDir 'SHA256SUMS.txt'
Set-Content -LiteralPath $sums -Value ("{0}  {1}" -f $hash, (Split-Path -Leaf $zip)) -Encoding ascii
Write-Host ("{0}  {1:N0} MB" -f $zip, ((Get-Item $zip).Length / 1MB))
Write-Host ("sha256 {0}" -f $hash)
