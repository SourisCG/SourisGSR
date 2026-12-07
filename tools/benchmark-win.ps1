# SourisGSR Windows recording benchmark.
#
# Records 1080p60 for 10 minutes with the NVENC/AMF/QSV hardware path and then
# prints the file's frame count, average frame rate and muxing statistics. Run
# from an elevated PowerShell while a representative game is running.
#
#   powershell -ExecutionPolicy Bypass -File tools/benchmark-win.ps1 `
#       -Sgsr .\dist\windows\sgsr.exe -FfmpegDir C:\ffmpeg -Seconds 600
#
# The script intentionally does not touch the overlay or settings files; it
# passes everything through the CLI so it can be run against a dist build.
# Use -DryRun to validate/print the command without starting a recording.

param(
    [string]$Sgsr = "$PSScriptRoot\..\dist\windows\sgsr.exe",
    [string]$FfmpegDir = "C:\proyectos\SourisGSR\.deps\ffmpeg",
    [string]$OutDir = "$env:USERPROFILE\Videos\SourisGSR\benchmark",
    [int]$Seconds = 600,
    [int]$Fps = 60,
    [string]$Encoder = "auto",
    [string]$Codec = "h264",
    [string]$Source = "screen",
    [string]$Audio = "default_output",
    [switch]$Verbose,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path $Sgsr)) {
    throw "sgsr.exe not found at '$Sgsr'. Pass -Sgsr <path>."
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$stamp = Get-Date -Format "yyyyMMdd_HHmmss"
$outFile = Join-Path $OutDir "benchmark_${stamp}.mp4"
$logFile = Join-Path $OutDir "benchmark_${stamp}.log"
$ffprobe = Join-Path $FfmpegDir "bin\ffprobe.exe"

$arguments = @(
    "-w", $Source,
    "-f", "$Fps",
    "-s", "1920x1080",
    "-c", "mp4",
    "-k", $Codec,
    "-encoder", $Encoder,
    "-a", $Audio,
    "-o", $outFile
)
if ($Verbose) { $arguments += "-v" }

Write-Host "Recording $Seconds s at ${Fps} fps to $outFile"
Write-Host "Command: $Sgsr $($arguments -join ' ')"
if ($DryRun) {
    Write-Host "Dry run: not starting sgsr."
    return
}

$timer = [System.Diagnostics.Stopwatch]::StartNew()
$proc = Start-Process -FilePath $Sgsr -ArgumentList $arguments -PassThru -NoNewWindow `
    -RedirectStandardOutput $logFile -RedirectStandardError "${logFile}.err"
Start-Sleep -Seconds $Seconds
if (-not $proc.HasExited) {
    # SourisGSR stops cleanly on Ctrl+C; Stop-Process is the closest analogue.
    Stop-Process -Id $proc.Id -Force
    Start-Sleep -Seconds 2
}
$timer.Stop()

Write-Host ""
Write-Host "=== Recording log (tail) ==="
if (Test-Path $logFile) {
    Get-Content $logFile -Tail 40
    if (Test-Path "${logFile}.err") { Get-Content "${logFile}.err" -Tail 20 }
}

if (-not (Test-Path $outFile)) {
    throw "No output file was produced; see $logFile"
}

if (Test-Path $ffprobe) {
    Write-Host ""
    Write-Host "=== ffprobe ==="
    $probeArgs = @(
        "-v", "error",
        "-select_streams", "v:0",
        "-count_frames",
        "-show_entries", "stream=width,height,r_frame_rate,avg_frame_rate,nb_read_frames,codec_name,pix_fmt,color_range",
        "-show_entries", "format=duration,size,bit_rate",
        "-of", "default=noprint_wrappers=1",
        $outFile
    )
    & $ffprobe @probeArgs
} else {
    Write-Warning "ffprobe not found at $ffprobe; skipping frame statistics"
}

Write-Host ""
Write-Host "Expected frames: $($Seconds * $Fps); elapsed wall time: $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
Write-Host "Output: $outFile"
Write-Host "Log:    $logFile"
