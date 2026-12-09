param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Configuration = "Release",
    [switch]$Clean,
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$StudioDir = Join-Path $RepoRoot "AbuXRStudio"
$BuildDir = Join-Path $StudioDir "build"

# Locate Visual Studio 2022 Community/Professional/Enterprise
$VsCandidates = @(
    "C:\Program Files\Microsoft Visual Studio\2022\Community",
    "C:\Program Files\Microsoft Visual Studio\2022\Professional",
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
)

$VsPath = $VsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $VsPath) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $VsPath = & $vswhere -version "[17.0,18.0)" -property installationPath | Select-Object -First 1
    }
}
if (-not $VsPath) {
    throw "Visual Studio 2022 (v17.x) not found. Please install Visual Studio 2022 with Desktop development with C++."
}

$VsDevCmd = Join-Path $VsPath "Common7\Tools\VsDevCmd.bat"
$CmakeExe = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$NinjaExe = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
$CTestExe = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"

if (-not (Test-Path $CmakeExe)) { $CmakeExe = "cmake" }
if (-not (Test-Path $CTestExe)) { $CTestExe = "ctest" }

Write-Host "=== Abu XR Studio Build ===" -ForegroundColor Cyan
Write-Host "VS 2022: $VsPath"
Write-Host "Config : $Configuration"

if ($Clean -and (Test-Path $BuildDir)) {
    Write-Host "Cleaning $BuildDir..."
    Remove-Item -Recurse -Force $BuildDir
}

# Import MSVC x64 environment into current PowerShell process
$envDump = cmd.exe /c "`"$VsDevCmd`" -arch=amd64 -host_arch=amd64 -no_logo && set"
foreach ($line in $envDump) {
    if ($line -match "^([^=]+)=(.*)$") {
        [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
    }
}

$NinjaDir = Split-Path -Parent $NinjaExe
if (Test-Path $NinjaDir) {
    $env:PATH = "$NinjaDir;$env:PATH"
}

$ConfigureArgs = @(
    "-S", $StudioDir,
    "-B", $BuildDir,
    "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=$Configuration"
)

Write-Host "Configuring CMake..." -ForegroundColor Yellow
& $CmakeExe @ConfigureArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }

Write-Host "Building AbuXRStudio..." -ForegroundColor Yellow
& $CmakeExe --build $BuildDir --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

if ($RunTests) {
    Write-Host "Running CTest Suite..." -ForegroundColor Yellow
    Push-Location $BuildDir
    try {
        & $CTestExe --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "CTest failed ($LASTEXITCODE)" }
    } finally {
        Pop-Location
    }

    $StudioExe = Join-Path $BuildDir "abu-xr-studio.exe"
    Write-Host "Running abu-xr-studio.exe --headless-selftest..." -ForegroundColor Yellow
    & $StudioExe --headless-selftest
    if ($LASTEXITCODE -ne 0) { throw "Headless selftest failed ($LASTEXITCODE)" }
}

Write-Host "=== Build Complete: $BuildDir\abu-xr-studio.exe ===" -ForegroundColor Green
