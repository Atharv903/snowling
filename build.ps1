param(
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [switch]$Clean,
    [switch]$Selftest
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"

# Ensure VS C++ environment is loaded if cl.exe is not already on PATH
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "vswhere.exe not found. Please install Visual Studio Build Tools 2022 with VCTools."
    }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw "Visual Studio C++ x64 build tools not found."
    }
    $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $vcvars)) {
        throw "vcvars64.bat not found at $vcvars"
    }
    Write-Host "Loading MSVC environment from $vcvars..."
    $envLines = cmd /c "`"$vcvars`" >nul 2>&1 && set"
    foreach ($line in $envLines) {
        if ($line -match "^([^=]+)=(.*)$") {
            [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
        }
    }
}

# Ensure CMake / Ninja on PATH if installed to default locations
foreach ($extraPath in @("C:\Program Files\CMake\bin", "$env:LOCALAPPDATA\Microsoft\WinGet\Links")) {
    if ((Test-Path $extraPath) -and ($env:PATH -notlike "*$extraPath*")) {
        $env:PATH = "$extraPath;$env:PATH"
    }
}

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}

$generator = if (Get-Command ninja.exe -ErrorAction SilentlyContinue) { "Ninja" } else { "NMake Makefiles" }
Write-Host "Configuring Snowling ($Config, $generator)..."
cmake -S $Root -B $BuildDir -G $generator "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Building Snowling ($Config)..."
cmake --build $BuildDir --config $Config
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$exe = Join-Path $BuildDir "Snowling.exe"
if (-not (Test-Path $exe)) {
    $exe = Join-Path $BuildDir "$Config\Snowling.exe"
}
Write-Host "Built: $exe"

if ($Selftest) {
    Write-Host "Running --selftest..."
    & $exe --selftest
    exit $LASTEXITCODE
}
