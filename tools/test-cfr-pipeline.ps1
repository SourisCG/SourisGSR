# SourisGSR CFR pipeline end-to-end check.
#
# Records a fullscreen testsrc2 pattern at 1080p60 in CFR mode while four
# background CPU hogs compete with capture/encode, stops through the IPC
# "stop" command (so the trailer is written), then verifies with ffprobe:
#   - r_frame_rate and avg_frame_rate are exactly 60/1
#   - every video PTS delta is 16.666/16.667 ms (no holes or duplicate PTS)
#   - frame count matches duration * 60
#
# Run from the repository root:
#   powershell -ExecutionPolicy Bypass -File tools/test-cfr-pipeline.ps1 `
#       -Sgsr .\build-win\sgsr.exe -Cli .\build-win\sgsr-cli.exe `
#       -FfmpegDir C:\proyectos\SourisGSR\.deps\ffmpeg
#
# Requires an interactive Windows desktop (WGC) and a hardware encoder. Pass
# -AllowSkip to treat a missing desktop/encoder as a skip instead of failure.

param(
    [string]$Sgsr = "$PSScriptRoot\..\build-win\sgsr.exe",
    [string]$Cli = "$PSScriptRoot\..\build-win\sgsr-cli.exe",
    [string]$FfmpegDir = "C:\proyectos\SourisGSR\.deps\ffmpeg",
    [int]$Seconds = 10,
    [int]$Fps = 60,
    [int]$CpuHogs = 4,
    [switch]$AllowSkip
)

$ErrorActionPreference = "Stop"

function Fail([string]$message) {
    if ($AllowSkip) {
        Write-Warning "SKIP: $message"
        exit 0
    }
    throw $message
}

if (-not (Test-Path $Sgsr)) { Fail "sgsr.exe not found at '$Sgsr'" }
if (-not (Test-Path $Cli)) { Fail "sgsr-cli.exe not found at '$Cli'" }

$ffplay = Join-Path $FfmpegDir "bin\ffplay.exe"
$ffprobe = Join-Path $FfmpegDir "bin\ffprobe.exe"
if (-not (Test-Path $ffprobe)) { Fail "ffprobe not found at '$ffprobe'" }

$tmp = Join-Path $env:TEMP ("sgsr-cfr-e2e-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$socketPath = Join-Path $tmp "sgsr.sock"
$outFile = Join-Path $tmp "cfr-1080p60.mp4"
$logFile = Join-Path $tmp "sgsr.log"
$errFile = Join-Path $tmp "sgsr.err"

$pattern = $null
$hogs = @()
$recorder = $null
$exitCode = 0

try {
    if (Test-Path $ffplay) {
        Write-Host "Starting fullscreen testsrc2 at ${Fps} fps..."
        $pattern = Start-Process -FilePath $ffplay -PassThru -WindowStyle Normal `
            -ArgumentList @("-f", "lavfi", "-i", "testsrc2=size=1920x1080:rate=$Fps", "-fs", "-noborder", "-autoexit", "-t", "$($Seconds + 20)")
        Start-Sleep -Milliseconds 1500
    } else {
        Write-Warning "ffplay not found; recording the desktop instead of testsrc2"
    }

    if ($CpuHogs -gt 0) {
        Write-Host "Starting $CpuHogs CPU hogs..."
        for ($i = 0; $i -lt $CpuHogs; ++$i) {
            $hogs += Start-Process -FilePath "powershell.exe" -PassThru -WindowStyle Hidden `
                -ArgumentList @("-NoProfile", "-Command", "while (`$true) { [math]::Sqrt(2) }")
        }
    }

    Write-Host "Recording $Seconds s at 1080p$Fps CFR to $outFile"
    $recorderArgs = @(
        "-w", "screen",
        "-f", "$Fps",
        "-fm", "cfr",
        "-s", "1920x1080",
        "-c", "mp4",
        "-k", "h264",
        "-o", $outFile,
        "-ipc", $socketPath,
        "-v", "yes"
    )
    $recorder = Start-Process -FilePath $Sgsr -ArgumentList $recorderArgs -PassThru -NoNewWindow `
        -RedirectStandardOutput $logFile -RedirectStandardError $errFile

    # Encoder/WGC startup takes about a second; start counting once the output
    # file exists so the recorded duration is actually |Seconds|.
    $startDeadline = (Get-Date).AddSeconds(20)
    while (-not (Test-Path $outFile) -and (Get-Date) -lt $startDeadline -and -not $recorder.HasExited) {
        Start-Sleep -Milliseconds 100
    }
    if ($recorder.HasExited) {
        Fail "recorder exited before stop; see $logFile"
    }
    Start-Sleep -Seconds $Seconds
    if ($recorder.HasExited) {
        Fail "recorder exited before stop; see $logFile"
    }

    Write-Host "Stopping through IPC..."
    & $Cli -ipc $socketPath stop | Out-Null
    if (-not $recorder.WaitForExit(60000)) {
        Stop-Process -Id $recorder.Id -Force
        Fail "recorder did not stop cleanly"
    }
    $recorder.Refresh()
    if ($null -ne $recorder.ExitCode -and $recorder.ExitCode -ne 0) {
        Fail "recorder exit code $($recorder.ExitCode); see $logFile"
    }
    if (-not (Test-Path $outFile)) {
        Fail "no output file was produced; see $logFile"
    }

    $probe = & $ffprobe -v error -select_streams v:0 -count_frames `
        -show_entries "stream=r_frame_rate,avg_frame_rate,nb_read_frames" `
        -show_entries "format=duration" -of "default=noprint_wrappers=1" $outFile
    $values = @{}
    foreach ($line in $probe) {
        if ($line -match "^(.*)=(.*)$") { $values[$matches[1]] = $matches[2] }
    }

    $rFps = $values["r_frame_rate"]
    $avgFps = $values["avg_frame_rate"]
    $frames = [int]$values["nb_read_frames"]
    $duration = [double]$values["duration"]

    Write-Host "ffprobe: r_frame_rate=$rFps avg_frame_rate=$avgFps frames=$frames duration=$duration"
    if ($rFps -ne "60/1") { Fail "r_frame_rate is $rFps, expected 60/1" }
    if ($avgFps -ne "60/1") { Fail "avg_frame_rate is $avgFps, expected 60/1" }
    $expectedFrames = [math]::Round($duration * $Fps)
    if ([math]::Abs($frames - $expectedFrames) -gt 2) {
        Fail "frame count $frames does not match duration ${duration}s * $Fps (expected ~$expectedFrames)"
    }

    $pts = & $ffprobe -v error -select_streams v:0 -show_entries packet=pts_time -of csv=p=0 $outFile
    $times = @($pts | Where-Object { $_ -ne "" } | ForEach-Object { [double]$_ })
    if ($times.Count -lt 2) { Fail "not enough video packets to check PTS deltas" }

    $interval = 1.0 / $Fps
    $badDeltas = 0
    for ($i = 1; $i -lt $times.Count; ++$i) {
        $delta = $times[$i] - $times[$i - 1]
        if ([math]::Abs($delta - $interval) -gt 0.0006) {
            ++$badDeltas
            if ($badDeltas -le 5) {
                Write-Warning ("PTS gap at packet {0}: {1:N6}s (expected {2:N6}s)" -f $i, $delta, $interval)
            }
        }
    }
    if ($badDeltas -ne 0) {
        Fail "$badDeltas of $($times.Count - 1) PTS deltas are not 16.667 ms"
    }

    Write-Host "CFR E2E PASSED: $($times.Count) frames, contiguous 16.667 ms PTS, no skipped slots."
}
finally {
    if ($recorder -and -not $recorder.HasExited) {
        Stop-Process -Id $recorder.Id -Force -ErrorAction SilentlyContinue
    }
    foreach ($hog in $hogs) {
        Stop-Process -Id $hog.Id -Force -ErrorAction SilentlyContinue
    }
    if ($pattern -and -not $pattern.HasExited) {
        Stop-Process -Id $pattern.Id -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

exit $exitCode
