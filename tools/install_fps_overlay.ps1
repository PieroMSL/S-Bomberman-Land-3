# Adds a small PS2 progress-rate overlay to the local runtime.
# Run from the project root after reviewing the draft PR.
# Does not change the ISO, generated MIPS code, or the default rendering path.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$target = Join-Path $root 'native/vendor/PS2Recomp/ps2xRuntime/src/lib/ps2_runtime.cpp'
if (!(Test-Path -LiteralPath $target -PathType Leaf)) { throw "Runtime source missing: $target" }

$encoding = New-Object System.Text.UTF8Encoding($false)
$source = [System.IO.File]::ReadAllText($target)
$anchor = '        const uint64_t prePresentNs = perfEnabled ? bl3perf::nowNs() : 0u;'
$marker = 'BL3_SHOW_FPS: independent host and guest counters'
if ($source.Contains($marker)) { Write-Host 'FPS overlay already installed.'; exit 0 }
if (!$source.Contains($anchor)) { throw 'Expected presentation anchor not found; runtime differs. No changes made.' }
if ($source.Split([string[]]@($anchor), [System.StringSplitOptions]::None).Length -ne 2) {
    throw 'Presentation anchor is not unique. No changes made.'
}
$overlay = @'
        // BL3_SHOW_FPS: independent host and guest counters.
        // Keep this in the presentation thread; never modify the guest clock.
        if (std::getenv("BL3_SHOW_FPS"))
        {
            static double previousSample = 0.0;
            static uint64_t previousGuestVsync = 0;
            static double guestVsyncPerSecond = 0.0;
            const double now = GetTime();
            const uint64_t guestVsync = m_eeScheduler->currentVSyncTick();
            if (previousSample == 0.0)
            {
                previousSample = now;
                previousGuestVsync = guestVsync;
            }
            else if (now - previousSample >= 0.5)
            {
                const double seconds = now - previousSample;
                guestVsyncPerSecond = guestVsync >= previousGuestVsync
                    ? static_cast<double>(guestVsync - previousGuestVsync) / seconds : 0.0;
                previousSample = now;
                previousGuestVsync = guestVsync;
            }
            DrawRectangle(6, 6, 120, 25, Color{0, 0, 0, 120});
            DrawText(TextFormat("PS2 FPS: %.1f", guestVsyncPerSecond), 12, 11, 14,
                     Color{110, 225, 160, 255});
        }
'@
$newline = if ($source.Contains("`r`n")) { "`r`n" } else { "`n" }
$overlay = $overlay.Replace("`r`n", "`n").Replace("`n", $newline)
$updated = $source.Replace($anchor, $overlay + $newline + $anchor)
$backupDir = Join-Path $root 'backups'
if (!(Test-Path -LiteralPath $backupDir)) { New-Item -ItemType Directory -Path $backupDir | Out-Null }
$backup = Join-Path $backupDir ('ps2_runtime_pre_fps_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff') + '.cpp')
Copy-Item -LiteralPath $target -Destination $backup
[System.IO.File]::WriteAllText($target, $updated, $encoding)
Write-Host "Overlay installed in active runtime. Backup: $backup"
Write-Host 'Enable only when launching: $env:BL3_SHOW_FPS = "1"'
Write-Host 'Rebuild with: .\native\build_runtime.cmd game'
