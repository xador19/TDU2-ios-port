# Hands-free street benchmark (tdu2-sg): boots a copy of a save that resumes on the street,
# taps through the title for a short while (later taps would open the pause menu), and reports
# the guest frame rate over a window (seconds after launch).
# Usage: road_bench.ps1 -Name <run> [-Scale 3] [-Save runs\play\user] [-From 40] [-To 100] [-Extra @(...)]
param(
    [Parameter(Mandatory)] [string] $Name,
    [int] $Scale = 3,
    [string] $Save = "runs\play\user",
    [int] $AutoAdvance = 24,
    [int] $From = 40,
    [int] $To = 100,
    [string[]] $Extra = @()
)
$root = Split-Path $PSScriptRoot -Parent
$args = @("--resolution_scale=$Scale", "--pinyon_shift_fh1_render_fps_limit=120",
          "--host_present_fps_limit=0", "--pinyon_shift_fh1_source_presentation=true") + $Extra
# GPU busy %, power and clock every second while the game runs (nvidia-smi).
$gpuLog = Join-Path $root "runs\$Name.gpu.csv"
$smi = Start-Process nvidia-smi -ArgumentList @("--query-gpu=timestamp,utilization.gpu,power.draw,clocks.gr",
    "--format=csv,noheader,nounits", "-lms", "1000", "-f", "`"$gpuLog`"") -WindowStyle Hidden -PassThru
$gpuStart = Get-Date
& (Join-Path $PSScriptRoot "boot_capture.ps1") -Name $Name -Project tdu2-sg -Backend vulkan `
    -Save $Save -AutoAdvance $AutoAdvance -Shots @($From, $To) -Extra $args | Out-Null
while (Get-Process tdu2 -ErrorAction SilentlyContinue) { Start-Sleep 1 }
Stop-Process -Id $smi.Id -ErrorAction SilentlyContinue
$log = Get-ChildItem (Join-Path $root "runs\$Name") -Filter "tdu2*.log" | Sort-Object Name
$first = Select-String -Path $log.FullName -Pattern "^\[[\d-]+ ([\d:.]+)\].*" |
    ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -First 1
$t0 = [TimeSpan]::Parse($first)
$samples = foreach ($m in Select-String -Path $log.FullName -Pattern "^\[[\d-]+ ([\d:.]+)\].*TDU2 guest fps ([\d.]+)") {
    $t = ([TimeSpan]::Parse($m.Matches[0].Groups[1].Value) - $t0).TotalSeconds
    if ($t -ge $From -and $t -le $To) { [double]$m.Matches[0].Groups[2].Value }
}
if (-not $samples) { "no fps samples between ${From}s and ${To}s"; return }
$stats = $samples | Measure-Object -Average -Minimum -Maximum
"{0}: street fps avg {1:N1}, min {2:N1}, max {3:N1} ({4} samples)" -f $Name, $stats.Average,
    $stats.Minimum, $stats.Maximum, $stats.Count
$gpuRows = Get-Content $gpuLog -ErrorAction SilentlyContinue | ForEach-Object {
    $f = $_ -split ",\s*"
    $d = [datetime]::MinValue; if (-not [datetime]::TryParse($f[0], [ref]$d)) { return }
    $t = ($d - $gpuStart).TotalSeconds
    if ($t -ge $From -and $t -le $To) { [pscustomobject]@{ Util = [double]$f[1]; Power = [double]$f[2]; Clock = [double]$f[3] } }
}
if ($gpuRows) {
    "{0}: GPU busy {1:N0}%, power {2:N0} W, clock {3:N0} MHz" -f $Name,
        ($gpuRows | Measure-Object Util -Average).Average, ($gpuRows | Measure-Object Power -Average).Average,
        ($gpuRows | Measure-Object Clock -Average).Average
}
