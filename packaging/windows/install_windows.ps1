<#
.SYNOPSIS
    Installs SourisGSR for the current Windows user.
.DESCRIPTION
    Copies the staged Windows distribution (binaries, FFmpeg DLLs, UI assets)
    to %LOCALAPPDATA%\Programs\SourisGSR, adds it to the user's PATH, and
    creates a Start Menu shortcut for sgsr-ui.exe.
#>

param(
    [string]$DistDir = "$PSScriptRoot\..\..\dist\windows",
    [string]$InstallDir = "$env:LOCALAPPDATA\Programs\SourisGSR",
    [bool]$AddToPath = $true,
    [bool]$CreateShortcut = $true
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path (Join-Path $DistDir "sgsr.exe")) -or -not (Test-Path (Join-Path $DistDir "sgsr-ui.exe"))) {
    Write-Error "Distribution directory '$DistDir' is incomplete. Run packaging\windows\build_dist.ps1 first."
}

$ResolvedDist = (Resolve-Path $DistDir).Path

# Stop any running SourisGSR processes from the target folder before overwriting
foreach ($procName in @("sgsr-ui", "sgsr", "gsr-video-player", "sgsr-game-tracker")) {
    Get-Process -Name $procName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Milliseconds 300

Write-Host "Installing SourisGSR to $InstallDir..." -ForegroundColor Cyan
if (Test-Path $InstallDir) {
    Remove-Item -Recurse -Force $InstallDir
}
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null

Copy-Item "$ResolvedDist\*" -Destination $InstallDir -Recurse -Force

# Generate sourigsg.ico from images\sourisgsr_logo.png for the Start Menu shortcut
$LogoPng = Join-Path $InstallDir "images\sourisgsr_logo.png"
$IcoPath = Join-Path $InstallDir "sourisgsr.ico"
if ((Test-Path $LogoPng) -and -not (Test-Path $IcoPath)) {
    try {
        Add-Type -AssemblyName System.Drawing
        $srcImg = [System.Drawing.Bitmap]::FromFile($LogoPng)
        $bmp = New-Object System.Drawing.Bitmap(64, 64)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.DrawImage($srcImg, 0, 0, 64, 64)
        $g.Dispose()
        $srcImg.Dispose()

        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $pngBytes = $ms.ToArray()
        $ms.Dispose()
        $bmp.Dispose()

        # Write a PNG-encoded single-image ICO (supported since Windows Vista)
        $fs = [System.IO.File]::Open($IcoPath, [System.IO.FileMode]::Create)
        $bw = New-Object System.IO.BinaryWriter($fs)
        $bw.Write([uint16]0)                 # Reserved
        $bw.Write([uint16]1)                 # Type: 1 = ICO
        $bw.Write([uint16]1)                 # Count: 1
        $bw.Write([byte]64)                  # Width
        $bw.Write([byte]64)                  # Height
        $bw.Write([byte]0)                   # Color count
        $bw.Write([byte]0)                   # Reserved
        $bw.Write([uint16]1)                 # Planes
        $bw.Write([uint16]32)                # BitCount
        $bw.Write([uint32]$pngBytes.Length)  # BytesInRes
        $bw.Write([uint32]22)                # ImageOffset (6 + 16)
        $bw.Write($pngBytes)
        $bw.Dispose()
        $fs.Dispose()
    } catch {
        Write-Warning "Could not generate sourisgsr.ico: $_"
    }
}

if ($AddToPath) {
    $userPath = [Environment]::GetEnvironmentVariable("PATH", "User")
    $entries = @()
    if ($userPath) {
        $entries = $userPath -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }
    }
    $alreadyPresent = $false
    foreach ($e in $entries) {
        if ($e.TrimEnd('\') -ieq $InstallDir.TrimEnd('\')) {
            $alreadyPresent = $true
            break
        }
    }
    if (-not $alreadyPresent) {
        $newPath = if ($userPath) { "$userPath;$InstallDir" } else { $InstallDir }
        [Environment]::SetEnvironmentVariable("PATH", $newPath, "User")
        Write-Host "Added $InstallDir to User PATH." -ForegroundColor Green
    } else {
        Write-Host "$InstallDir is already in User PATH." -ForegroundColor Gray
    }
}

if ($CreateShortcut) {
    $startMenu = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
    if (-not (Test-Path $startMenu)) {
        New-Item -ItemType Directory -Force -Path $startMenu | Out-Null
    }
    $shortcutPath = Join-Path $startMenu "SourisGSR.lnk"
    $wsh = New-Object -ComObject WScript.Shell
    $sc = $wsh.CreateShortcut($shortcutPath)
    $sc.TargetPath = Join-Path $InstallDir "sgsr-ui.exe"
    $sc.Arguments = "launch-show"
    $sc.WorkingDirectory = $InstallDir
    $sc.Description = "SourisGSR - GPU Screen Recorder Overlay"
    if (Test-Path $IcoPath) {
        $sc.IconLocation = "$IcoPath,0"
    }
    $sc.Save()
    Write-Host "Created Start Menu shortcut: $shortcutPath" -ForegroundColor Green
}

Write-Host "`n>>> SourisGSR installed cleanly at $InstallDir! <<<" -ForegroundColor Green

