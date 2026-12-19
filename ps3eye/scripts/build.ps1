<#
    Builds ps3eye-cli.exe and ps3eye-gui.exe with Zig's bundled Clang/libc++
    (target x86_64-windows-gnu). Zig is used as a self-contained C++ toolchain,
    so no Visual Studio installation is needed.

    Usage:
        powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -ZigExe C:\path\to\zig.exe

    If -ZigExe is omitted, "zig" is looked up in PATH.
    A CMakeLists.txt is also provided for MSVC/MinGW builds with CMake.
#>
[CmdletBinding()]
param(
    [string]$ZigExe
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $ZigExe) {
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { $ZigExe = $cmd.Source }
}
if (-not $ZigExe -or -not (Test-Path -LiteralPath $ZigExe)) {
    throw 'Zig not found. Pass -ZigExe <path to zig.exe> or use CMake with MSVC.'
}
$ZigExe = (Resolve-Path -LiteralPath $ZigExe).Path
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
if (-not $env:ZIG_GLOBAL_CACHE_DIR) {
    $env:ZIG_GLOBAL_CACHE_DIR = Join-Path $build '.zig-global-cache'
}
if (-not $env:ZIG_LOCAL_CACHE_DIR) {
    $env:ZIG_LOCAL_CACHE_DIR = Join-Path $build '.zig-local-cache'
}

$includes = @(
    '-I', (Join-Path $root 'include'),
    '-I', (Join-Path $root 'src'),
    '-I', (Join-Path $root 'third_party\stb')
)
$lib = @(
    (Join-Path $root 'src\ps3eye.cpp'),
    (Join-Path $root 'src\image_io.cpp'),
    (Join-Path $root 'src\avi_writer.cpp')
)
$common = @('-std=c++20', '-O2', '-target', 'x86_64-windows-gnu') + $includes

Write-Host 'Building ps3eye-cli.exe...'
& $ZigExe c++ @common @lib (Join-Path $root 'apps\ps3eye_cli.cpp') `
    -o (Join-Path $build 'ps3eye-cli.exe') -lwinusb -lsetupapi
if ($LASTEXITCODE -ne 0) { throw "ps3eye-cli build failed ($LASTEXITCODE)" }

Write-Host 'Building ps3eye-gui.exe...'
& $ZigExe c++ @common @lib (Join-Path $root 'apps\ps3eye_gui.cpp') `
    '-Wl,--subsystem,windows' `
    -o (Join-Path $build 'ps3eye-gui.exe') `
    -lwinusb -lsetupapi -luser32 -lgdi32 -lcomctl32 -lshell32
if ($LASTEXITCODE -ne 0) { throw "ps3eye-gui build failed ($LASTEXITCODE)" }

Write-Host 'Building ps3eye_dshow.dll (DirectShow filter)...'
& $ZigExe c++ @common (Join-Path $root 'src\ps3eye.cpp') `
    (Join-Path $root 'src\dshow_filter.cpp') -shared `
    -o (Join-Path $build 'ps3eye_dshow.dll') `
    -lole32 -loleaut32 -ladvapi32 -lwinusb -lsetupapi
if ($LASTEXITCODE -ne 0) { throw "ps3eye_dshow build failed ($LASTEXITCODE)" }

Write-Host 'Embedding driver package and filter DLL into installer...'
& powershell.exe -NoProfile -ExecutionPolicy Bypass `
    -File (Join-Path $root 'tools\embed_payload.ps1') `
    -ProjectRoot $root -DllPath (Join-Path $build 'ps3eye_dshow.dll')
if ($LASTEXITCODE -ne 0) { throw "embed_payload failed ($LASTEXITCODE)" }

Write-Host 'Building PS3EyeSetup.exe...'
& $ZigExe c++ @common '-I', (Join-Path $root 'installer') `
    (Join-Path $root 'installer\ps3eye_setup.cpp') `
    '-Wl,--subsystem,windows' `
    -o (Join-Path $build 'PS3EyeSetup.exe') `
    -luser32 -lgdi32 -lshell32 -lsetupapi -lcrypt32 -ladvapi32
if ($LASTEXITCODE -ne 0) { throw "PS3EyeSetup build failed ($LASTEXITCODE)" }

Write-Host "Done:"
Get-ChildItem $build -File |
    Where-Object { $_.Name -match '^(ps3eye|PS3Eye).*\.(exe|dll)$' } |
    Select-Object Name, Length | Format-Table -AutoSize
