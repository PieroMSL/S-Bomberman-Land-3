param(
    [switch]$ValidateOnly,
    [switch]$Diagnostics,
    [switch]$Perf,
    [switch]$NoVuWorker,
    [switch]$NoVuAotStatic,
    [ValidateSet(1,2,4,8)][int]$Ssaa = 4,
    [ValidateSet('ja','es')][string]$Idioma = 'ja',
    [switch]$SinFiltro,
    [ValidateRange(0, 600)][int]$MaxSeconds = 0
)
$ErrorActionPreference = 'Stop'
function Get-Sha256([string]$Path) {
    $stream = [System.IO.File]::OpenRead($Path)
    $algorithm = [System.Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-', '') }
    finally { $algorithm.Dispose(); $stream.Dispose() }
}
$projectRoot = Split-Path $PSScriptRoot -Parent
# Copies the memory card folder when it holds something newer than the last copy. Keeps the 40 newest copies.
# To restore one: close the game and copy its BISLPM-* folders over native/build/tools/ps2xRuntime/saves.
$savesDirectory = Join-Path $projectRoot 'native/build/tools/ps2xRuntime/saves'
$saveCopies = Join-Path $projectRoot 'partidas_copia'
function Copy-SaveSnapshot {
    try {
        $files = @(Get-ChildItem -LiteralPath $savesDirectory -Recurse -File -ErrorAction Stop)
        if (!$files) { return }
        $latest = ($files | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTime
        if (((Get-Date) - $latest).TotalSeconds -lt 3) { return }  # the game may still be writing
        $target = Join-Path $saveCopies ($latest.ToString('yyyyMMdd_HHmmss'))
        if (Test-Path -LiteralPath $target) { return }
        $partial = "$target.tmp"
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Recurse -Force }
        New-Item -ItemType Directory -Path $partial -Force | Out-Null
        Copy-Item -Path (Join-Path $savesDirectory '*') -Destination $partial -Recurse -Force
        Rename-Item -LiteralPath $partial -NewName (Split-Path $target -Leaf)
        Get-ChildItem -LiteralPath $saveCopies -Directory | Where-Object { $_.Name -match '^\d{8}_\d{6}$' } |
            Sort-Object Name -Descending | Select-Object -Skip 40 | Remove-Item -Recurse -Force
    } catch { Write-Host "No se pudo copiar la partida: $($_.Exception.Message)" -ForegroundColor Yellow }
}
$binary = Join-Path $projectRoot 'native/build/tools/ps2xRuntime/BombermanLand3.exe'
$elf = Join-Path $projectRoot 'work/original/SLPM_626.43'
$iso = Join-Path $projectRoot 'BombermanLand3JPN.iso'
try {
    foreach ($file in @($binary, $elf, $iso)) {
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Falta el archivo necesario: $file" }
    }
    $manifestPath = Join-Path $projectRoot 'native/runtime_dependencies.json'
    if (!(Test-Path -LiteralPath $manifestPath)) { throw 'Falta native/runtime_dependencies.json; restaura la configuracion del proyecto.' }
    $dependencies = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    foreach ($dll in $dependencies.local_dlls) {
        if (!(Test-Path -LiteralPath (Join-Path (Split-Path $binary) $dll))) { throw "Falta la dependencia $dll junto al ejecutable." }
    }
    $original = Get-Content -LiteralPath (Join-Path $projectRoot 'native/original_resources.json') -Raw | ConvertFrom-Json
    $isoFile = Get-Item -LiteralPath $iso
    $isoHash = $original.iso_sha256
    if ($isoFile.Length -ne $original.iso_bytes -or $isoFile.LastWriteTimeUtc.Ticks -ne ([datetime]$original.iso_utc).ToUniversalTime().Ticks) {
        $isoHash = Get-Sha256 $iso
        if ($isoHash -ne $original.iso_sha256) { throw 'La ISO difiere del original japones verificado. Restaura BombermanLand3JPN.iso.' }
    }
    $elfHash = Get-Sha256 $elf
    if ($elfHash -ne $original.elf_sha256) { throw 'El ELF difiere del original japones verificado.' }
    $record = [ordered]@{
        executable = $binary
        executable_sha256 = Get-Sha256 $binary
        executable_utc = (Get-Item -LiteralPath $binary).LastWriteTimeUtc.ToString('o')
        working_directory = $projectRoot
        elf = $elf
        elf_sha256 = $elfHash
        iso = $iso
        iso_bytes = $isoFile.Length
        iso_sha256 = $isoHash
        diagnostics = [bool]$Diagnostics
        maximum_seconds = $MaxSeconds
        perf = [bool]$Perf
        vu_worker = -not $NoVuWorker
        vu_aot_static = -not $NoVuAotStatic
        ssaa = $Ssaa
        filter = -not $SinFiltro
    }
    Write-Host 'Bomberman Land 3 - ISO japonesa original'
    Write-Host "EXE: $binary"
    Write-Host "SHA256: $($record.executable_sha256)"
    if ($ValidateOnly) { $record | ConvertTo-Json; exit 0 }
    if (Get-Process -Name BombermanLand3 -ErrorAction SilentlyContinue | Where-Object { !$_.Path -or $_.Path -eq (Get-Item -LiteralPath $binary).FullName }) { throw 'Ya hay una instancia de Bomberman abierta. Cierra esa ventana antes de iniciar otra.' }
    $runDirectory = Join-Path $projectRoot ('reports/runs/' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
    New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
    foreach ($name in @('BL3_INPUT_FILE','BL3_BACKGROUND','BL3_TRACE','BL3_PAD_AUDIT','BL3_RPC_AUDIT','BL3_CAPTURE','BL3_RAM_SNAPSHOT','BL3_DMA_DUMP','BL3_EVENT_DUMP','BL3_WATCH_EVENT','BL3_PERF','BL3_PRESENT_STATS','BL3_VU_WORKER','BL3_VU_AOT_STATIC','BL3_VU_AOT_VERIFY','BL3_PGS_SSAA')) {
        Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue
    }
    # Per-second timing ([bl3:perf], [bl3:present], [vu1-perf]); cheap enough for normal play.
    if ($Perf) { $env:BL3_PERF = '1'; $env:BL3_PRESENT_STATS = '1' }
    # VU1 on its own thread (measured: Hotel lobby 18 -> 26 VSync/s). -NoVuWorker keeps it inline.
    $env:BL3_VU_WORKER = if ($NoVuWorker) { '0' } else { '1' }
    # VU1 AOT static blocks (verified bit-identical over 4.7M runs; ~20% less VU1 time). -NoVuAotStatic disables.
    $env:BL3_VU_AOT_STATIC = if ($NoVuAotStatic) { '0' } else { '1' }
    # paraLLEl-GS super-sampling. 4x by default: fixed-route lobby measures 22 VSync/s at 1x, 2x and 4x (VU1-bound).
    $env:BL3_PGS_SSAA = [string]$Ssaa
    # Sharper picture and more vivid colours, drawn by the GPU. F9 switches it while playing; -SinFiltro starts without it.
    $env:BL3_PRESENT_FILTER = if ($SinFiltro) { '0' } else { '1' }
    if ($Diagnostics) {
        $env:BL3_TRACE = '1'
        $env:BL3_PAD_AUDIT = '1'
        $env:BL3_RPC_AUDIT = '1'
        $env:BL3_CAPTURE = Join-Path $runDirectory 'frame.png'
    }
    Copy-SaveSnapshot
    $stdout = Join-Path $runDirectory 'stdout.log'
    $stderr = Join-Path $runDirectory 'stderr.log'
    # The game reads its files from the folder of the ELF. The Spanish folder is made by tools/build_localized_folder.py.
    $gameElf = $elf
    if ($Idioma -eq 'es') {
        $gameElf = Join-Path $projectRoot 'work/localized/es/SLPM_626.43'
        if (-not (Test-Path -LiteralPath $gameElf)) { throw 'Falta el juego en espanol. Sigue native/localization/TRADUCCION.md para crearlo.' }
    }
    $game = Start-Process -FilePath $binary -ArgumentList ('"' + $gameElf + '" "' + $iso + '"') -WorkingDirectory $projectRoot -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    $record.pid = $game.Id
    $record | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $runDirectory 'launch.json') -Encoding UTF8
    Set-Content -LiteralPath (Join-Path $projectRoot 'reports/latest_run.txt') -Value $runDirectory -Encoding UTF8
    Write-Host "Registros: $runDirectory"
    $deadline = if ($MaxSeconds) { [DateTime]::UtcNow.AddSeconds($MaxSeconds) } else { [DateTime]::MaxValue }
    $ticks = 0
    while (!$game.WaitForExit(1000) -and [DateTime]::UtcNow -lt $deadline) { if ((++$ticks % 5) -eq 0) { Copy-SaveSnapshot } }
    $bounded = !$game.HasExited
    if ($bounded) { $game.Kill(); $game.WaitForExit() }
    # Refresh the Process snapshot after exit; a missing ExitCode is not an exit code of zero.
    $game.WaitForExit()
    $game.Refresh()
    Start-Sleep -Seconds 3
    Copy-SaveSnapshot
    $blocked = [bool](Select-String -LiteralPath $stderr -SimpleMatch '[guest-branch:missing-target]' -Quiet)
    $exitCode = $game.ExitCode
    $codeAvailable = $null -ne $exitCode
    $outcome = if ($blocked) { 'missing_guest_target' }
               elseif ($bounded) { 'time_limit' }
               elseif (!$codeAvailable) { 'unknown_exit_code' }
               elseif ($exitCode -eq 0) { 'completed' }
               else { 'process_error' }
    [ordered]@{
        exit_code = $exitCode
        exit_code_available = $codeAvailable
        bounded_stop = $bounded
        missing_guest_target = $blocked
        outcome = $outcome
    } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $runDirectory 'result.json') -Encoding UTF8
    if ($blocked) { throw "El juego se detuvo por un destino MIPS pendiente. Registros: $runDirectory" }
    if (!$bounded -and !$codeAvailable) { throw "No se pudo recuperar el codigo de salida del proceso. Registros: $runDirectory" }
    if (!$bounded -and $exitCode -ne 0) { throw "El juego termino con error $exitCode. Registros: $runDirectory" }
    exit 0
} catch {
    Write-Host $_.Exception.Message -ForegroundColor Red
    exit 1
}
