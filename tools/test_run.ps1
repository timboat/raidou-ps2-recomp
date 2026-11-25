# Boot test: runs ONE copy of the recompiled game for N seconds, then stops it by its own process id.
# Logs go to logs\run<Name>_out.txt / _err.txt. The runtime caps itself at 60 fps (raylib SetTargetFPS).
#   powershell -File tools\test_run.ps1 -Name 8 -Seconds 90                  (minimised, logs only)
#   powershell -File tools\test_run.ps1 -Name 9 -Seconds 60 -Shots 20,40,58  (visible window, PNG screenshots
#                                                                              logs\run9_shot_<t>.png at those seconds)
#   Test runs are silent: SPU2 audio is muted (PS2X_AUDIO_MUTE=1) and written to logs\run<Name>_audio.wav instead.
#   -Sound plays it through the speakers.
param([string]$Name = "x", [int]$Seconds = 90, [string]$Shots = "", [string]$Keys = "", [switch]$Sound)
$r = Split-Path -Parent $PSScriptRoot
if (-not $Sound) { $env:PS2X_AUDIO_MUTE = "1" } else { Remove-Item Env:PS2X_AUDIO_MUTE -ErrorAction SilentlyContinue }
$env:PS2X_AUDIO_DUMP = "$r\logs\run${Name}_audio.wav"
# Test runs use their own memory card folder, never the player's saves\mc0.
if (-not $env:PS2X_MC_ROOT) { $env:PS2X_MC_ROOT = "$r\run\mc0_test" }
if (Get-Process ps2EntryRunner -ErrorAction SilentlyContinue) { "a copy is already running; not starting another"; exit 1 }
$exe = "$r\build\runtime\ps2xRuntime\Release\ps2EntryRunner.exe"
New-Item -ItemType Directory -Force "$r\run", "$r\logs" | Out-Null

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class RaidouWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint mapType);
}
"@

# -Keys "50:ENTER,62:X": key presses posted to the game window (no focus needed), held ~150 ms.
$vk = @{ ENTER = 0x0D; X = 0x58; C = 0x43; Z = 0x5A; V = 0x56; SPACE = 0x20; UP = 0x26; DOWN = 0x28; LEFT = 0x25; RIGHT = 0x27; ESC = 0x1B; TAB = 0x09; W = 0x57; A = 0x41; S = 0x53; D = 0x44 }
$keyList = [System.Collections.Generic.List[object]]::new()
foreach ($k in ($Keys -split "[, ]+" | Where-Object { $_ -ne "" })) { $p2 = $k -split ":"; $keyList.Add(@([double]$p2[0], $p2[1].ToUpper())) }
function Send-GameKey($hwnd, $name) {
    $code = $vk[$name]; if (-not $code) { "unknown key $name"; return }
    $scan = [RaidouWin]::MapVirtualKey([uint32]$code, 0)
    # Arrow keys are extended keys (lParam bit 24); without it GLFW reads their scancode as the numpad key.
    if ($code -ge 0x25 -and $code -le 0x28) { $scan = $scan -bor 0x100 }
    $down = [IntPtr](1 -bor ($scan -shl 16)); $up = [IntPtr]([int64](1 -bor ($scan -shl 16) -bor (1 -shl 30) -bor (1 -shl 31)))
    [RaidouWin]::PostMessage($hwnd, 0x0100, [IntPtr]$code, $down) | Out-Null
    Start-Sleep -Milliseconds 150
    [RaidouWin]::PostMessage($hwnd, 0x0101, [IntPtr]$code, $up) | Out-Null
}
$shotList = @($Shots -split "[,; ]+" | Where-Object { $_ -ne "" } | ForEach-Object { [int]$_ })
$style = if ($shotList.Count -gt 0 -or $keyList.Count -gt 0) { "Normal" } else { "Minimized" }
$p = Start-Process -FilePath $exe -ArgumentList "`"$r\game\SLUS_214.31`"" -WorkingDirectory "$r\run" -WindowStyle $style `
    -RedirectStandardOutput "$r\logs\run${Name}_out.txt" -RedirectStandardError "$r\logs\run${Name}_err.txt" -PassThru
$start = Get-Date
$pending = [System.Collections.Generic.List[int]]::new(); $shotList | Sort-Object | ForEach-Object { $pending.Add($_) }
while (((Get-Date) - $start).TotalSeconds -lt $Seconds -and -not $p.HasExited) {
    Start-Sleep -Milliseconds 250
    $elapsed = ((Get-Date) - $start).TotalSeconds
    while ($keyList.Count -gt 0 -and $elapsed -ge $keyList[0][0]) {
        $p.Refresh(); Send-GameKey $p.MainWindowHandle $keyList[0][1]; "key $($keyList[0][1]) at $([int]$elapsed) s"; $keyList.RemoveAt(0)
    }
    if ($pending.Count -gt 0 -and $elapsed -ge $pending[0]) {
        $t = $pending[0]; $pending.RemoveAt(0)
        $p.Refresh(); $h = $p.MainWindowHandle
        $rect = New-Object RaidouWin+RECT
        if ($h -ne [IntPtr]::Zero -and [RaidouWin]::GetClientRect($h, [ref]$rect) -and $rect.Right -gt 0) {
            $bmp = New-Object System.Drawing.Bitmap $rect.Right, $rect.Bottom
            $g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc()
            [RaidouWin]::PrintWindow($h, $hdc, 3) | Out-Null   # PW_CLIENTONLY | PW_RENDERFULLCONTENT
            $g.ReleaseHdc($hdc); $g.Dispose()
            $bmp.Save("$r\logs\run${Name}_shot_$t.png", [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
            "shot at $t s"
        } else { "no window for shot at $t s" }
    }
}
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; "stopped $($p.Id) after $Seconds s" } else { "exited by itself, code $($p.ExitCode)" }
