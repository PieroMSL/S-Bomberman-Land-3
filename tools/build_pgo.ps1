<#
Profile-guided optimization (PGO) build of BombermanLand3.exe.

Steps:
  1. Incremental build (native/build_runtime.cmd game) and a relink with ninja -d keeprsp to keep the linker
     response file.
  2. Instrumented link (/GENPROFILE) into work/pgo/instr.
  3. Training:
     - VU1 replay of a lobby recording (BL3_VU_BENCH, see ps2_vu_bench.cpp);
     - optionally the lobby route of the game (tools/lobby_route.script), so that graphics, audio, IOP and EE code
       are trained too.
     Counters are saved with pgosweep.exe while the process runs (both end the process abruptly).
  4. Optimized link (/USEPROFILE) and copy over native/build/tools/ps2xRuntime/BombermanLand3.exe
     (the previous EXE is kept as BombermanLand3.nopgo.exe).

The recording is created once with the game (it holds VU1 code/data from the disc: keep it local):
  BL3_VU_WORKER=1 BL3_VU_AOT_STATIC=1 BL3_VU_REC=work\pgo\lobby.vurec BL3_VU_REC_DELAY=195 BL3_VU_REC_JOBS=60
  python tools/run_input_script.py vurec tools/lobby_route.script 40

Usage:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools/build_pgo.ps1 [-SkipGameTraining] [-SkipBuild]
#>
param(
    [string]$Recording = "work\pgo\lobby.vurec",
    [switch]$SkipGameTraining,
    [switch]$SkipBuild,
    [int]$GameMinutes = 30
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$build = Join-Path $root "native\build\tools"
$exeDir = Join-Path $build "ps2xRuntime"
$pgoDir = Join-Path $root "work\pgo\instr"
$recordingPath = Join-Path $root $Recording
if (-not (Test-Path $recordingPath)) { throw "Missing recording $recordingPath (see the header of this script)." }

$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$devCmd = Join-Path $vs "Common7\Tools\VsDevCmd.bat"
$ninja = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
$msvcVer = (Get-Content (Join-Path $vs "VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt")).Trim()
$msvcBin = Join-Path $vs "VC\Tools\MSVC\$msvcVer\bin\Hostx64\x64"
$pgosweep = Join-Path $msvcBin "pgosweep.exe"

function Invoke-DevCmd([string]$command) {
    cmd /c "set VSLANG=1033 && call `"$devCmd`" -arch=x64 -host_arch=x64 >nul && cd /d `"$build`" && $command"
    if ($LASTEXITCODE -ne 0) { throw "Command failed ($LASTEXITCODE): $command" }
}

function Invoke-Link([string]$profileFlag) {
    Invoke-DevCmd ("link.exe /nologo @CMakeFiles\ps2EntryRunner.rsp /out:`"$pgoDir\BombermanLand3.exe`" " +
        "/pdb:`"$pgoDir\BombermanLand3.pdb`" /machine:x64 /INCREMENTAL:NO /subsystem:console /DEBUG /LTCG " +
        "/OPT:REF /OPT:ICF /FORCE:MULTIPLE $profileFlag")
}

function Wait-Sweep([System.Diagnostics.Process]$process, [string]$name, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while (-not $process.HasExited -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 2 }
    if ($process.HasExited) { return $false }
    & $pgosweep "BombermanLand3.exe" "$pgoDir\BombermanLand3!$name.pgc" | Out-Null
    return $true
}

if (-not $SkipBuild) {
    cmd /c ".\native\build_runtime.cmd game < NUL"
    if ($LASTEXITCODE -ne 0) { throw "build_runtime.cmd failed ($LASTEXITCODE)" }
}
# Relink once with the response file kept (ninja deletes it after a successful link).
Remove-Item (Join-Path $exeDir "BombermanLand3.exe") -Force
Invoke-DevCmd "`"$ninja`" -d keeprsp ps2xRuntime/BombermanLand3.exe"
Copy-Item (Join-Path $exeDir "BombermanLand3.exe") (Join-Path $exeDir "BombermanLand3.nopgo.exe") -Force

# Instrumented build.
if (Test-Path $pgoDir) { Remove-Item $pgoDir -Recurse -Force }
New-Item -ItemType Directory -Force $pgoDir | Out-Null
Invoke-Link "/GENPROFILE:PGD=`"$pgoDir\BombermanLand3.pgd`""
Get-ChildItem $exeDir -Filter *.dll | Copy-Item -Destination $pgoDir
Copy-Item (Join-Path $exeDir "saves") $pgoDir -Recurse
Copy-Item (Join-Path $msvcBin "pgort140.dll") $pgoDir

$elf = Join-Path $root "work\original\SLPM_626.43"
$iso = Join-Path $root "BombermanLand3JPN.iso"
$common = @{ BL3_VU_WORKER = "1"; BL3_VU_AOT_STATIC = "1"; BL3_PGS_SSAA = "4"; BL3_BACKGROUND = "1" }
function Start-Instrumented([hashtable]$extra, [string]$log) {
    foreach ($k in $common.Keys) { Set-Item "env:$k" $common[$k] }
    foreach ($k in $extra.Keys) { Set-Item "env:$k" $extra[$k] }
    $p = Start-Process -FilePath "$pgoDir\BombermanLand3.exe" -ArgumentList "`"$elf`"", "`"$iso`"" -WorkingDirectory $pgoDir `
        -RedirectStandardError "$pgoDir\$log.err.log" -RedirectStandardOutput "$pgoDir\$log.out.log" -PassThru -WindowStyle Hidden
    foreach ($k in $extra.Keys) { Remove-Item "env:$k" }
    return $p
}

# Training 1: VU1 replay (three passes; swept during the last one).
$bench = Start-Instrumented @{ BL3_VU_BENCH = $recordingPath; BL3_VU_BENCH_ITERS = "3" } "bench"
while (-not $bench.HasExited -and -not (Select-String -Path "$pgoDir\bench.err.log" -Pattern "vu-bench\] iter=1" -Quiet)) { Start-Sleep -Seconds 2 }
Wait-Sweep $bench "bench" 0 | Out-Null
$bench.WaitForExit()

# Training 2: the game's lobby route, swept every two minutes.
if (-not $SkipGameTraining) {
    $game = Start-Instrumented @{ BL3_INPUT_SCRIPT = (Join-Path $root "tools\lobby_route.script") } "game"
    $deadline = (Get-Date).AddMinutes($GameMinutes)
    $n = 0
    while (-not $game.HasExited -and (Get-Date) -lt $deadline) {
        $n++
        if (-not (Wait-Sweep $game "game$n" 120)) { break }
        if (Select-String -Path "$pgoDir\game.err.log" -Pattern "pad-script\] done" -Quiet) {
            Wait-Sweep $game "gamelast" 60 | Out-Null
            break
        }
    }
    if (-not $game.HasExited) { Stop-Process -Id $game.Id -Force }
}

# Optimized build.
Invoke-Link "/USEPROFILE:PGD=`"$pgoDir\BombermanLand3.pgd`""
Copy-Item "$pgoDir\BombermanLand3.exe" (Join-Path $exeDir "BombermanLand3.exe") -Force
Copy-Item "$pgoDir\BombermanLand3.pdb" (Join-Path $exeDir "BombermanLand3.pdb") -Force
$hash = (Get-FileHash (Join-Path $exeDir "BombermanLand3.exe") -Algorithm SHA256).Hash
Write-Host "PGO build ready: $hash"
