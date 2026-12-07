<#
.SYNOPSIS
    Builds and packages SourisGSR for Windows 11.
.DESCRIPTION
    Compiles sgsr.exe, sgsr-cli.exe, libsouris_gsr / souris_gsr_shared-6.dll,
    sgsr-ui.exe (full ShadowPlay overlay), all overlay helper tools
    (sgsr-ui-cli, sgsr-game-tracker, gsr-video-player/thumbnailer/metadata/editor),
    and the Rust SDK (souris-gsr-sdk --features ffi), then stages dist/windows.
#>

param(
    [string]$OutputDir = "$PSScriptRoot\..\..\dist\windows",
    [string]$BuildRoot = "$PSScriptRoot\..\..\build-win",
    [string]$FfmpegDir = "",
    [string]$VcpkgRoot = $env:VCPKG_ROOT
)

$ErrorActionPreference = "Stop"

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "  Building SourisGSR for Windows 11       " -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan

$RepoRoot = (Resolve-Path "$PSScriptRoot\..\..").Path
$DepsDir = Join-Path $RepoRoot ".deps"

# Ensure Python user Scripts (meson/ninja) and .deps\bin (pkg-config) are on PATH if present
$candidatePaths = @(
    (Join-Path $DepsDir "bin"),
    "$env:APPDATA\Python\Python314\Scripts",
    "$env:APPDATA\Python\Python313\Scripts",
    "$env:APPDATA\Python\Python312\Scripts"
)
foreach ($p in $candidatePaths) {
    if ((Test-Path $p) -and ($env:PATH -notlike "*$p*")) {
        $env:PATH = "$p;$env:PATH"
    }
}

if (-not (Get-Command meson -ErrorAction SilentlyContinue)) {
    Write-Error "meson not found in PATH. Install with 'pip install meson ninja'."
}
if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) {
    Write-Error "cargo not found in PATH. Install Rust toolchain."
}

# Locate prebuilt FFmpeg (.deps\ffmpeg or C:\ffmpeg) or fall back to vcpkg manifest
if ([string]::IsNullOrWhiteSpace($FfmpegDir)) {
    if (Test-Path (Join-Path $DepsDir "ffmpeg\include\libavcodec\avcodec.h")) {
        $FfmpegDir = Join-Path $DepsDir "ffmpeg"
    } elseif (Test-Path "C:\ffmpeg\include\libavcodec\avcodec.h") {
        $FfmpegDir = "C:\ffmpeg"
    }
}

$FfmpegBinDir = $null
if (-not [string]::IsNullOrWhiteSpace($FfmpegDir) -and (Test-Path $FfmpegDir)) {
    Write-Host "--> Using FFmpeg from $FfmpegDir" -ForegroundColor Yellow
    $FfmpegBinDir = Join-Path $FfmpegDir "bin"
    $env:PATH = "$FfmpegBinDir;$env:PATH"
    $env:PKG_CONFIG_PATH = "$(Join-Path $FfmpegDir 'lib\pkgconfig');$env:PKG_CONFIG_PATH"
    $env:LIB = "$(Join-Path $FfmpegDir 'lib');$env:LIB"
    $env:INCLUDE = "$(Join-Path $FfmpegDir 'include');$env:INCLUDE"

    $localVcpkgInc = Join-Path $DepsDir "vcpkg\x64-windows\include"
    if (Test-Path $localVcpkgInc) {
        $env:INCLUDE = "$localVcpkgInc;$env:INCLUDE"
    }
} else {
    if ([string]::IsNullOrWhiteSpace($VcpkgRoot) -and (Test-Path "C:\vcpkg")) {
        $VcpkgRoot = "C:\vcpkg"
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
        $FfmpegBinDir = "$RepoRoot\vcpkg_installed\x64-windows\bin"
        $env:PATH = "$FfmpegBinDir;$env:PATH"
        $env:PKG_CONFIG_PATH = "$RepoRoot\vcpkg_installed\x64-windows\lib\pkgconfig;$env:PKG_CONFIG_PATH"
        $env:LIB = "$RepoRoot\vcpkg_installed\x64-windows\lib;$env:LIB"
        $env:INCLUDE = "$RepoRoot\vcpkg_installed\x64-windows\include;$env:INCLUDE"
    }
}

# Prepare Output Directory
if (Test-Path $OutputDir) {
    Remove-Item -Recurse -Force $OutputDir
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
New-Item -ItemType Directory -Path "$OutputDir\include" -Force | Out-Null

$CoreBuildDir = Join-Path $BuildRoot "core"
$OverlayBuildDir = Join-Path $BuildRoot "overlay"

# 1. Build core (sgsr.exe, sgsr-cli.exe, libsouris_gsr, souris_gsr_shared)
Write-Host "--> Configuring & building core..." -ForegroundColor Yellow
if (Test-Path $CoreBuildDir) {
    Remove-Item -Recurse -Force $CoreBuildDir
}
& meson setup $CoreBuildDir "$RepoRoot\core" --vsenv --buildtype=release -Db_vscrt=md -Dportal=false -Dapp_audio=false -Dcapabilities=false -Dsystemd=false -Dnvidia_suspend_fix=false
if ($LASTEXITCODE -ne 0) { Write-Error "Meson setup failed for core." }

& meson compile -C $CoreBuildDir
if ($LASTEXITCODE -ne 0) { Write-Error "Meson compile failed for core." }

& meson test -C $CoreBuildDir --print-errorlogs
if ($LASTEXITCODE -ne 0) { Write-Error "Core tests failed." }

# 2. Build overlay (sgsr-ui.exe + helper tools + test_overlay_win.exe)
Write-Host "--> Configuring & building overlay..." -ForegroundColor Yellow
if (Test-Path $OverlayBuildDir) {
    Remove-Item -Recurse -Force $OverlayBuildDir
}
& meson setup $OverlayBuildDir "$RepoRoot\overlay" --vsenv --buildtype=release -Db_vscrt=md
if ($LASTEXITCODE -ne 0) { Write-Error "Meson setup failed for overlay." }

& meson compile -C $OverlayBuildDir
if ($LASTEXITCODE -ne 0) { Write-Error "Meson compile failed for overlay." }

& meson test -C $OverlayBuildDir --print-errorlogs
if ($LASTEXITCODE -ne 0) { Write-Error "Overlay tests failed." }

# 3. Stage binaries, DLLs, SDK libs, headers & runtime assets
Write-Host "--> Staging binaries, FFmpeg DLLs, and UI assets..." -ForegroundColor Yellow
foreach ($item in @("sgsr.exe", "sgsr-cli.exe", "souris_gsr_shared-6.dll", "souris_gsr_shared.lib", "libsouris_gsr.a")) {
    $src = Join-Path $CoreBuildDir $item
    if (Test-Path $src) { Copy-Item $src -Destination $OutputDir -Force }
}
if (Test-Path (Join-Path $CoreBuildDir "libsouris_gsr.a")) {
    Copy-Item (Join-Path $CoreBuildDir "libsouris_gsr.a") -Destination (Join-Path $OutputDir "souris_gsr.lib") -Force
}

$overlayBins = @(
    "sgsr-ui.exe",
    "tools\gsr-ui-cli\sgsr-ui-cli.exe",
    "tools\gsr-game-tracker\sgsr-game-tracker.exe",
    "tools\gsr-video-player\gsr-video-player.exe",
    "tools\gsr-video-thumbnailer\gsr-video-thumbnailer.exe",
    "tools\gsr-video-metadata\gsr-video-metadata.exe",
    "tools\gsr-video-editor\gsr-video-editor.exe"
)
foreach ($rel in $overlayBins) {
    $src = Join-Path $OverlayBuildDir $rel
    if (-not (Test-Path $src)) {
        Write-Error "Missing built overlay artifact: $src"
    }
    Copy-Item $src -Destination $OutputDir -Force
}

if ($FfmpegBinDir -and (Test-Path $FfmpegBinDir)) {
    Get-ChildItem $FfmpegBinDir -Filter "*.dll" | Copy-Item -Destination $OutputDir -Force
}

foreach ($assetDir in @("images", "shaders", "translations", "external_licenses")) {
    $srcDir = Join-Path "$RepoRoot\overlay" $assetDir
    if (Test-Path $srcDir) {
        Copy-Item $srcDir -Destination (Join-Path $OutputDir $assetDir) -Recurse -Force
    }
}

Copy-Item "$RepoRoot\include\souris_gsr.h" -Destination "$OutputDir\include\" -Force
Copy-Item "$RepoRoot\LICENSE" -Destination "$OutputDir\" -ErrorAction SilentlyContinue

# 4. Build Rust SDK (--features ffi)
Write-Host "--> Building Rust SDK (souris-gsr-sdk --features ffi)..." -ForegroundColor Yellow
$env:SOURIS_GSR_LIB_DIR = $CoreBuildDir
& cargo build --release --features ffi --manifest-path "$RepoRoot\sdk\rust\souris-gsr-sdk\Cargo.toml"
if ($LASTEXITCODE -ne 0) { Write-Error "Failed to build Rust SDK." }

Write-Host "`n>>> SourisGSR Windows 11 package built successfully at $OutputDir! <<<" -ForegroundColor Green
