param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Debug"
)

$ErrorActionPreference = "Stop"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "Visual Studio with C++ x64 tools not found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$cmakeDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$ninjaDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
$buildDir = Join-Path $PSScriptRoot ("build\" + $Config.ToLowerInvariant())

$tmpBat = Join-Path $env:TEMP ("etab_build_" + $Config.ToLowerInvariant() + "_" + $PID + ".cmd")
$batContent = @"
@echo off
call "$vcvars" > nul
if %errorlevel% neq 0 exit /b %errorlevel%
set "PATH=$cmakeDir;$ninjaDir;%PATH%"
cmake -S "$PSScriptRoot" -B "$buildDir" -G Ninja -DCMAKE_BUILD_TYPE=$Config
if %errorlevel% neq 0 exit /b %errorlevel%
cmake --build "$buildDir" --target Etab etab_m1_test etab_m2_test etab_m3_test etab_m4_test etab_m5_test etab_m6_test
if %errorlevel% neq 0 exit /b %errorlevel%
"@

try {
    Set-Content -Path $tmpBat -Value $batContent -Encoding ASCII
    cmd.exe /c "`"$tmpBat`""
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
} finally {
    Remove-Item -Path $tmpBat -Force -ErrorAction SilentlyContinue
}
