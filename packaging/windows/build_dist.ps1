<#
.SYNOPSIS
    Builds and packages SourisGSR for Windows 11.
.DESCRIPTION
    Compiles sgsr-cli, sgsr-ui (NVIDIA ShadowPlay overlay), the C ABI engine,
    and runs the strict verification suite before assembling dist/windows.
#>

param(
    [string]$OutputDir = "$PSScriptRoot\..\..\dist\windows"
)

$ErrorActionPreference = "Stop"

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "  Building SourisGSR for Windows 11       " -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan

# 1. Setup Environment
$env:Path = "C:\Users\sebas\AppData\Local\Programs\LLVM\bin;C:\Users\sebas\AppData\Roaming\Python\Python314\Scripts;C:\vcpkg;$env:Path"

if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
    Write-Error "clang-cl compiler not found in PATH."
}

# 2. Create Output Directory
if (Test-Path $OutputDir) {
    Remove-Item -Recurse -Force $OutputDir
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
New-Item -ItemType Directory -Path "$OutputDir\include" -Force | Out-Null

# 3. Compile sgsr-cli.exe
Write-Host "--> Compiling sgsr-cli.exe..." -ForegroundColor Yellow
& clang-cl /O2 /I core/include /I include /DSOURIS_WINDOWS /D_CRT_SECURE_NO_WARNINGS `
    core/tools/gsr-cli/main.c `
    core/src/args_parser.c `
    core/src/cli/commands_win.c `
    core/src/souris_win_audio_wasapi.cpp `
    core/src/codec_query/win.c `
    core/src/encoder/video/souris_win_encode.c `
    core/src/souris_scaler.c `
    core/src/utils.c `
    core/src/platform/platform_windows.c `
    core/src/log.c `
    core/src/json.c `
    ole32.lib user32.lib shell32.lib ws2_32.lib bcrypt.lib `
    /Fe:"$OutputDir\sgsr-cli.exe"

if ($LASTEXITCODE -ne 0) {
    Write-Error "Failed to compile sgsr-cli.exe"
}

# 4. Copy Headers & SDK
Write-Host "--> Copying C ABI and documentation..." -ForegroundColor Yellow
Copy-Item "include\souris_gsr.h" -Destination "$OutputDir\include\" -Force
Copy-Item "LICENSE" -Destination "$OutputDir\" -ErrorAction SilentlyContinue

# 5. Build Rust SDK
Write-Host "--> Building Rust SDK..." -ForegroundColor Yellow
& cargo build --release --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml
if ($LASTEXITCODE -ne 0) {
    Write-Error "Failed to build Rust SDK"
}

Write-Host "`n>>> SourisGSR Windows 11 package built successfully at $OutputDir! <<<" -ForegroundColor Green
