# SPDX-License-Identifier: GPL-3.0-or-later
# Puts the XC1 DE build toolchain on PATH for this PowerShell session. The build scripts dot-source it when
# $env:XC1DE_ENV points here:   $env:XC1DE_ENV = "$PWD\tools\setup\xc1de-env.ps1"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$dirs = @(
    'C:\Program Files\LLVM\bin',
    'C:\Program Files\CMake\bin',
    (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe'),
    'C:\VulkanSDK\1.4.363.0\Bin',
    'C:\Program Files\dotnet',
    'C:\Program Files (x86)\Microsoft Visual Studio\Installer'   # vswhere, which vcvars64.bat calls
)
foreach ($d in $dirs) { if ((Test-Path $d) -and ($env:Path -notlike "*$d*")) { $env:Path = "$d;$env:Path" } }

# MSVC + Windows SDK environment (INCLUDE, LIB, ...) that clang-cl links against.
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if ((Test-Path $vcvars) -and -not $env:VCToolsInstallDir) {
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
    }
}
$venvPy = Join-Path $repo 'tools\.venv\Scripts\python.exe'
if (Test-Path $venvPy) { $env:XC1DE_PYTHON = $venvPy }

# Zig (the release link compiles the lift with it), FFmpeg (movie decoders, avcodec-63 = FFmpeg 9.0) and vcpkg's
# libvorbis / libvpx (the films' sound and the VP9 films).
$zig = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages') -Filter 'zig.zig_*' -ErrorAction SilentlyContinue |
    ForEach-Object { Get-ChildItem $_.FullName -Filter 'zig.exe' -Recurse -ErrorAction SilentlyContinue } | Select-Object -First 1
if ($zig) { $env:XC1DE_ZIG = $zig.FullName }
$ffRoot = if ($env:XC1DE_FFMPEG_ROOT) { $env:XC1DE_FFMPEG_ROOT } else { Join-Path (Split-Path -Parent $repo) 'ffmpeg' }
$ff = Get-ChildItem $ffRoot -Directory -ErrorAction SilentlyContinue | Select-Object -First 1
if ($ff) { $env:NXRT_FFMPEG_DIR = $ff.FullName }
# (vcvars sets VCPKG_ROOT to Visual Studio's own vcpkg, which has no libraries installed: look for the library itself.)
$vcpkgWithLibs = foreach ($v in @($env:XC1DE_VCPKG_ROOT, $env:VCPKG_ROOT, 'C:\vcpkg')) {
    if ($v -and (Test-Path (Join-Path $v 'installed\x64-windows-static\lib\vorbis.lib'))) { $v; break }
}
if ($vcpkgWithLibs) {
    $env:VCPKG_ROOT = $vcpkgWithLibs
} else {
    # A release built without libvorbis ships films with no sound and can hang a pair of cutscenes for ~35 s, and it
    # does so without any error (0.0.1 went out like that). So this no longer falls back to a silent build: the release
    # link refuses to configure. Install the libraries:  vcpkg install libvorbis:x64-windows-static libvpx:x64-windows-static
    # (a deliberately silent build still exists: set NXRT_ALLOW_NO_VORBIS=1 yourself, never for a release).
    Write-Warning 'libvorbis (vcpkg, x64-windows-static) not found: the release link will refuse to build. Install libvorbis and libvpx with vcpkg and set VCPKG_ROOT.'
}

