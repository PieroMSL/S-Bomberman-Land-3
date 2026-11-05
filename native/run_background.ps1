param([ValidateRange(1, 120)][int]$Seconds = 30)
$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot -Parent
$env:BL3_BACKGROUND = '1'
$env:BL3_TRACE = '1'
$env:BL3_CAPTURE = Join-Path $project 'reports/native_background_frame.png'
$binary = Join-Path $PSScriptRoot 'build/tools/ps2xRuntime/BombermanLand3.exe'
$elf = Join-Path $project 'work/original/SLPM_626.43'
$iso = Join-Path $project 'BombermanLand3JPN.iso'
$process = Start-Process -FilePath $binary -ArgumentList ('"' + $elf + '" "' + $iso + '"') `
    -WorkingDirectory $project -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $project 'reports/native_background_stdout.log') `
    -RedirectStandardError (Join-Path $project 'reports/native_background_stderr.log')
try {
    $process.PriorityClass = 'BelowNormal'
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    while (!$process.WaitForExit(1000) -and [DateTime]::UtcNow -lt $deadline) {}
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
} finally {
    if (!$process.HasExited) { $process.Kill() }
    $process.Dispose()
}
