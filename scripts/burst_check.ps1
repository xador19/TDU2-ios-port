# Flash and seam check on the red car save, with the same setup as perf_drive.ps1 (automatic drive,
# 720p, uncapped, windowed and muted): 500 frames captured back to back at 70 s, then
# runs\flicker_check.py (flashes) and runs\seam_check.py (the tile seam patch).
# Usage: .\scripts\burst_check.ps1 -Name X [-Extra @(...)]
param([Parameter(Mandatory = $true)] [string] $Name, [int] $Scale = 1, [string[]] $Extra = @())
$root = Split-Path -Parent $PSScriptRoot
$run = Join-Path $root "runs\$Name"
$base = @("--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1", "--host_present_fps_limit=0",
          "--pinyon_shift_fh1_source_presentation=true", "--clear_memory_page_state=false",
          "--tdu2_record", "--native_v2", "--tdu2_auto_advance_a_until=50",
          "--tdu2_auto_drive_from=58", "--tdu2_auto_drive_throttle=60", "--tdu2_auto_drive_steer=6",
          "--fullscreen=false", "--audio_mute=true", "--resolution_scale=$Scale",
          "--pinyon_shift_fh1_render_fps_limit=240", "--tdu2_quality_object_distance=2") + $Extra
Set-Location $root
& (Join-Path $root "scripts\boot_capture.ps1") -Name $Name -Project tdu2-v4 -Backend vulkan -Save "runs\play\user" `
  -AutoAdvance 24 -Shots @(62) -BurstAt 70 -BurstFrames 500 -Extra $base | Select-Object -Last 1
Push-Location $run
python ..\flicker_check.py | Select-Object -First 1
Pop-Location
python (Join-Path $root "runs\seam_check.py") $run
