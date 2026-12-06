<#
.SYNOPSIS
    Builds and packages SourisGSR for Windows 11.
.DESCRIPTION
    Compiles sgsr.exe, sgsr-cli.exe, libsouris_gsr, sgsr-ui.exe (ShadowPlay overlay),
    and the Rust SDK (souris-gsr-sdk) using Meson + vcpkg, then assembles dist/windows.
#>

param(
    [string]$OutputDir = "$PSScriptRoot\..\..\dist\windows",
    [string]$BuildRoot = "$PSScriptRoot\..\..\build-win",
    [string]$VcpkgRoot = $env:VCPKG_ROOT
)

$ErrorActionPreference = "Stop"

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "  Building SourisGSR for Windows 11       " -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan

$RepoRoot = (Resolve-Path "$PSScriptRoot\..\..").Path

if ([string]::IsNullOrWhiteSpace($VcpkgRoot)) {
    if (Test-Path "C:\vcpkg") {
        $VcpkgRoot = "C:\vcpkg"
    }
}

if (-not (Get-Command meson -ErrorAction SilentlyContinue)) {
    Write-Error "meson not found in PATH. Install with 'pip install meson ninja'."
}
if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) {
    Write-Error "cargo not found in PATH. Install Rust toolchain."
}

$VcpkgToolchain = if ($VcpkgRoot -and (Test-Path "$VcpkgRoot\scripts\buildsystems\vcpkg.cmake")) {
    "$VcpkgRoot\scripts\buildsystems\vcpkg.cmake"
} else {
    $null
}

if ($VcpkgRoot -and (Test-Path "$VcpkgRoot\vcpkg.exe")) {
    Write-Host "--> Installing vcpkg manifest dependencies..." -ForegroundColor Yellow
    Push-Location $RepoRoot
    & "$VcpkgRoot\vcpkg.exe" install --triplet x64-windows
    if ($LASTEXITCODE -ne 0) {
        Pop-Location
        Write-Error "vcpkg install failed."
    }
    Pop-Location
    $env:PKG_CONFIG_PATH = "$RepoRoot\vcpkg_installed\x64-windows\lib\pkgconfig;$env:PKG_CONFIG_PATH"
    $env:LIB = "$RepoRoot\vcpkg_installed\x64-windows\lib;$env:LIB"
    $env:INCLUDE = "$RepoRoot\vcpkg_installed\x64-windows\include;$env:INCLUDE"
}

if ($VcpkgToolchain) {
    $env:CMAKE_TOOLCHAIN_FILE = $VcpkgToolchain
}

# Prepare Output Directory
if (Test-Path $OutputDir) {
    Remove-Item -Recurse -Force $OutputDir
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
New-Item -ItemType Directory -Path "$OutputDir\include" -Force | Out-Null

$CoreBuildDir = Join-Path $BuildRoot "core"
$OverlayBuildDir = Join-Path $BuildRoot "overlay"

# 1. Build core (sgsr.exe, sgsr-cli.exe, libsouris_gsr)
Write-Host "--> Configuring & building core (sgsr.exe, sgsr-cli.exe, libsouris_gsr)..." -ForegroundColor Yellow
if (Test-Path $CoreBuildDir) {
    Remove-Item -Recurse -Force $CoreBuildDir
}
& meson setup $CoreBuildDir "$RepoRoot\core" --vsenv --buildtype=release -Dportal=false -Dapp_audio=false -Dcapabilities=false -Dsystemd=false -Dnvidia_suspend_fix=false
if ($LASTEXITCODE -ne 0) { Write-Error "Meson setup failed for core." }

& meson compile -C $CoreBuildDir
if ($LASTEXITCODE -ne 0) { Write-Error "Meson compile failed for core." }

& meson test -C $CoreBuildDir --print-errorlogs
if ($LASTEXITCODE -ne 0) { Write-Error "Core tests failed." }

# 2. Build overlay (sgsr-ui.exe, test_overlay_win.exe)
Write-Host "--> Configuring & building overlay (sgsr-ui.exe)..." -ForegroundColor Yellow
if (Test-Path $OverlayBuildDir) {
    Remove-Item -Recurse -Force $OverlayBuildDir
}
& meson setup $OverlayBuildDir "$RepoRoot\overlay" --vsenv --buildtype=release
if ($LASTEXITCODE -ne 0) { Write-Error "Meson setup failed for overlay." }

& meson compile -C $OverlayBuildDir
if ($LASTEXITCODE -ne 0) { Write-Error "Meson compile failed for overlay." }

& meson test -C $OverlayBuildDir --print-errorlogs
if ($LASTEXITCODE -ne 0) { Write-Error "Overlay tests failed." }

# 3. Copy Built Artifacts & Headers
Write-Host "--> Staging binaries and headers..." -ForegroundColor Yellow
foreach ($bin in @("sgsr.exe", "sgsr-cli.exe")) {
    $src = Join-Path $CoreBuildDir $bin
    if (Test-Path $src) { Copy-Item $src -Destination $OutputDir -Force }
}
$uiBin = Join-Path $OverlayBuildDir "sgsr-ui.exe"
if (Test-Path $uiBin) { Copy-Item $uiBin -Destination $OutputDir -Force }

Copy-Item "$RepoRoot\include\souris_gsr.h" -Destination "$OutputDir\include\" -Force
Copy-Item "$RepoRoot\LICENSE" -Destination "$OutputDir\" -ErrorAction SilentlyContinue

# 4. Build Rust SDK
Write-Host "--> Building Rust SDK (souris-gsr-sdk)..." -ForegroundColor Yellow
& cargo build --release --manifest-path "$RepoRoot\sdk\rust\souris-gsr-sdk\Cargo.toml"
if ($LASTEXITCODE -ne 0) { Write-Error "Failed to build Rust SDK." }

Write-Host "`n>>> SourisGSR Windows 11 package built successfully at $OutputDir! <<<" -ForegroundColor Green
