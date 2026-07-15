# builds pilot with cmake + ninja using the msvc toolchain
# usage: ./build.ps1

$ErrorActionPreference = "Stop"

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    # fallback to vswhere if build tools path differs
    $vsw = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vsw) {
        $base = & $vsw -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($base) { $vcvars = Join-Path $base "VC\Auxiliary\Build\vcvars64.bat" }
    }
}
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found." }

$root = $PSScriptRoot
$build = Join-Path $root "build"

$cmds = @(
    "call `"$vcvars`"",
    "cmake -S `"$root`" -B `"$build`" -G Ninja -DCMAKE_BUILD_TYPE=Release",
    "cmake --build `"$build`""
) -join " && "

cmd /c $cmds
exit $LASTEXITCODE
