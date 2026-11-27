# Performance bench on the red car save: the automatic drive (throttle 60 %, 6 % right, stays on the
# highway), uncapped (render limit 240), windowed and muted. While driving it samples the busiest
# threads (tools\sampler list) and GPU use (nvidia-smi); after, it prints the game's own fps
# ("TDU2 guest fps", every 5 s) for the driving part.
# Usage: .\scripts\perf_drive.ps1 -Name perf_720 -Scale 1 [-Extra @(...)]
param([Parameter(Mandatory = $true)] [string] $Name, [int] $Scale = 1, [string[]] $Extra = @(),
      [string] $Sample = "", [int] $Top = 45,  # -Sample "GPU Commands": also sample that thread's stacks
      [string] $Distance = "2",  # object distance (else tdu2.toml's saved one; X100 halves 720p fps)
      [long] $Affinity = 0, [int] $FpsLimit = 240)  # CPU core mask (0: all); render fps cap
$root = Split-Path -Parent $PSScriptRoot
$run = Join-Path $root "runs\$Name"
$base = @("--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1", "--host_present_fps_limit=0",
          "--pinyon_shift_fh1_source_presentation=true", "--clear_memory_page_state=false",
          "--tdu2_record", "--native_v2", "--tdu2_auto_advance_a_until=50",
          "--tdu2_auto_drive_from=58", "--tdu2_auto_drive_throttle=60", "--tdu2_auto_drive_steer=6",
          "--fullscreen=false", "--audio_mute=true", "--resolution_scale=$Scale",
          "--pinyon_shift_fh1_render_fps_limit=$FpsLimit",
          "--tdu2_quality_object_distance=$Distance") + $Extra
$capture = Join-Path $root "scripts\boot_capture.ps1"
$job = Start-Job -ScriptBlock {
  param($capture, $root, $name, $base, $affinity)
  Set-Location $root
  & $capture -Name $name -Project tdu2-v4 -Backend vulkan -Save "runs\play\user" -AutoAdvance 24 -Shots @(62, 95) -Extra $base -Affinity $affinity
} -ArgumentList $capture, $root, $Name, $base, $Affinity
Start-Sleep -Seconds 72
$sampler = Join-Path $root "tools\sampler\sampler.exe"
$threads = & $sampler tdu2.exe list 5 2>&1 | Select-Object -First 14
$gpu = & nvidia-smi --query-gpu=utilization.gpu,power.draw,clocks.gr --format=csv,noheader 2>&1
$stacks = if ($Sample) { & $sampler tdu2.exe $Sample 8 $Top 2>&1 } else { @() }
$job | Wait-Job | Receive-Job | Select-Object -Last 1
$job | Remove-Job
"== threads (5 s while driving)"; $threads
"== GPU: $gpu"
if ($stacks) { $stacks | Set-Content (Join-Path $run "stacks.txt"); "== $Sample stacks (also in stacks.txt)"; $stacks }
$log = Get-ChildItem $run -Filter "tdu2*.log" | Sort-Object LastWriteTime | ForEach-Object { Get-Content $_.FullName }
$fps = $log | Where-Object { $_ -match 'TDU2 guest fps ([\d.]+)' } | ForEach-Object { [double]$Matches[1] }
"== guest fps (every 5 s): " + ($fps -join ' ')
$drive = $fps | Select-Object -Last 6
if ($drive) { "== driving average {0:N1}" -f ($drive | Measure-Object -Average).Average }
