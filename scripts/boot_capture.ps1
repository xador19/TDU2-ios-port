# Boots tdu2.exe, screenshots its window at the given times (seconds), then closes it.
# Usage: boot_capture.ps1 -Name boot8 [-Backend vulkan|d3d12] [-Shots 45,75,105]
# tdu2-sg runs tap A/Start through the title and new-game prompts for -AutoAdvance seconds
# (default 78: the party is playable at about 80 s; later taps would open the pause menu).
param(
    [Parameter(Mandatory)] [string] $Name,
    [string] $Backend = "",
    [int[]] $Shots = @(45, 75, 105),
    [string[]] $Extra = @(),
    [long] $Affinity = 0,  # CPU core mask (e.g. 1 = first core only); 0 = leave as is
    [string] $Project = "tdu2",   # tdu2 (ReXGlue) or tdu2-sg (ShiftGlue)
    [string] $Plugin = "",        # GPU plugin; default xenos for tdu2, fh1 for tdu2-sg and tdu2-v4
    [int] $AutoAdvance = -1,      # seconds of A/Start taps (tdu2-sg); -1 = 78 for tdu2-sg, 0 = off
    [string] $Save = "",          # a user data folder copied in as the run's (e.g. runs\play\user)
    [string] $Monitor = "left",   # where the window goes: left, right or main (main: the old behavior)
    [int] $BurstAt = 0,           # after the shots: at this second, capture -BurstFrames frames back to back
    [int] $BurstFrames = 0        # (960x540, burst_NNN.png; for flicker checks)
)
if ($AutoAdvance -lt 0) { $AutoAdvance = if ($Project -eq "tdu2-sg") { 78 } else { 0 } }
if (-not $Plugin) { $Plugin = if ($Project -in @("tdu2-sg", "tdu2-v4")) { "fh1" } else { "xenos" } }

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Win32 {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT rect);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
}
"@

# Physical pixels for window positions and captures on every monitor.
[void][Win32]::SetProcessDPIAware()
Add-Type -AssemblyName System.Windows.Forms
$screens = [System.Windows.Forms.Screen]::AllScreens
$target = switch ($Monitor) {
    "left"  { $screens | Where-Object { -not $_.Primary } | Sort-Object { $_.Bounds.X } | Select-Object -First 1 }
    "right" { $screens | Where-Object { -not $_.Primary } | Sort-Object { $_.Bounds.X } | Select-Object -Last 1 }
    default { $null }
}

$root = Split-Path $PSScriptRoot -Parent
$run = Join-Path $root "runs\$Name"
Remove-Item -Recurse -Force $run -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $run | Out-Null
if ($Save) { Copy-Item -Recurse (Join-Path $root $Save) (Join-Path $run "user") }

$env:TDU2_GPU_BACKEND = $Backend
$exe = Join-Path $root "$Project\out\build\win-amd64-release\tdu2.exe"
$args = @("--game_data_root=`"$root\game`"", "--user_data_root=`"$run\user`"",
          "--log_file=`"$run\tdu2.log`"", "--log_level=debug", "--gpu_plugin=$Plugin") + $Extra
if ($AutoAdvance -gt 0) { $args += "--tdu2_auto_advance=$AutoAdvance" }
$p = Start-Process -FilePath $exe -ArgumentList $args -WorkingDirectory $run -PassThru
if ($Affinity -ne 0) { $p.ProcessorAffinity = [IntPtr]$Affinity }

$start = Get-Date
# Off the main monitor, so the run leaves it (and the focus) to whoever is using it.
if ($target) {
    $moved = $false
    while (-not $moved -and -not $p.HasExited -and ((Get-Date) - $start).TotalSeconds -lt 30) {
        Start-Sleep -Milliseconds 250
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            $b = $target.Bounds
            # SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
            $moved = [Win32]::SetWindowPos($p.MainWindowHandle, [IntPtr]::Zero, $b.X, $b.Y, 0, 0, 0x15)
        }
    }
    if (-not $moved) { "could not move the window to the $Monitor monitor" }
}
foreach ($t in $Shots) {
    while (((Get-Date) - $start).TotalSeconds -lt $t) {
        if ($p.HasExited) { break }
        Start-Sleep -Milliseconds 500
    }
    if ($p.HasExited) { "exited early with code $($p.ExitCode)"; break }
    $p.Refresh()
    $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { "no window at ${t}s"; continue }
    if (-not $target) {
        [void][Win32]::SetForegroundWindow($h)
        Start-Sleep -Milliseconds 300
    }
    $r = New-Object Win32+RECT
    [void][Win32]::GetClientRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $hgt = $r.Bottom - $r.Top
    if ($w -le 0 -or $hgt -le 0) { "no window area at ${t}s"; continue }
    $bmp = New-Object System.Drawing.Bitmap $w, $hgt
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    # The window's own pixels only (PW_CLIENTONLY | PW_RENDERFULLCONTENT), wherever it is.
    $hdc = $g.GetHdc()
    $ok = [Win32]::PrintWindow($h, $hdc, 3)
    $g.ReleaseHdc($hdc)
    if (-not $ok) { "window capture failed at ${t}s"; $g.Dispose(); $bmp.Dispose(); continue }
    $file = Join-Path $run ("shot_{0:D3}s.png" -f $t)
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    "captured $file (${w}x${hgt})"
}
if ($BurstFrames -gt 0 -and -not $p.HasExited) {
    while (((Get-Date) - $start).TotalSeconds -lt $BurstAt -and -not $p.HasExited) { Start-Sleep -Milliseconds 100 }
    $p.Refresh()
    $h = $p.MainWindowHandle
    $r = New-Object Win32+RECT
    [void][Win32]::GetClientRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $hgt = $r.Bottom - $r.Top
    $full = New-Object System.Drawing.Bitmap $w, $hgt
    $frames = New-Object System.Collections.Generic.List[System.Drawing.Bitmap]
    $times = New-Object System.Collections.Generic.List[double]
    $burstStart = Get-Date
    for ($i = 0; $i -lt $BurstFrames -and -not $p.HasExited; $i++) {
        $g = [System.Drawing.Graphics]::FromImage($full)
        $hdc = $g.GetHdc()
        [void][Win32]::PrintWindow($h, $hdc, 3)
        $g.ReleaseHdc($hdc); $g.Dispose()
        $small = New-Object System.Drawing.Bitmap 960, 540
        $gs = [System.Drawing.Graphics]::FromImage($small)
        $gs.DrawImage($full, 0, 0, 960, 540); $gs.Dispose()
        $frames.Add($small); $times.Add(((Get-Date) - $burstStart).TotalMilliseconds)
    }
    $full.Dispose()
    for ($i = 0; $i -lt $frames.Count; $i++) {
        $frames[$i].Save((Join-Path $run ("burst_{0:D3}.png" -f $i)), [System.Drawing.Imaging.ImageFormat]::Png)
        $frames[$i].Dispose()
    }
    "burst: $($frames.Count) frames in $([int]$times[$times.Count - 1]) ms"
}
if (-not $p.HasExited) { $p.Kill(); "closed after $([int]((Get-Date) - $start).TotalSeconds)s" }
