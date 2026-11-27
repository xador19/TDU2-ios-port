# As burst_check.ps1, on a copy of the user's 360 save (runs\play360\user; the run gets its own
# copy, the save itself is not touched): automatic drive from where the save is, 500 frames at
# 70 s, then the flash and seam checks. -Scale 3 is 4K, as the user plays.
# Usage: .\scripts\burst_check_360.ps1 -Name X [-Scale 3] [-Extra @(...)]
param([Parameter(Mandatory = $true)] [string] $Name, [int] $Scale = 3, [string[]] $Extra = @(),
      [int] $BurstAt = 70, [int[]] $Shots = @(62))
$root = Split-Path -Parent $PSScriptRoot
$run = Join-Path $root "runs\$Name"
$base = @("--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1", "--host_present_fps_limit=0",
          "--pinyon_shift_fh1_source_presentation=true", "--clear_memory_page_state=false",
          "--tdu2_record", "--native_v2", "--tdu2_auto_advance_a_until=50",
          "--tdu2_auto_drive_from=58", "--tdu2_auto_drive_throttle=60", "--tdu2_auto_drive_steer=6",
          "--fullscreen=false", "--audio_mute=true", "--resolution_scale=$Scale",
          "--pinyon_shift_fh1_render_fps_limit=120", "--tdu2_quality_object_distance=2") + $Extra
Set-Location $root
& (Join-Path $root "scripts\boot_capture.ps1") -Name $Name -Project tdu2-v4 -Backend vulkan -Save "runs\play360\user" `
  -AutoAdvance 24 -Shots $Shots -BurstAt $BurstAt -BurstFrames 500 -Extra $base | Select-Object -Last 1
Push-Location $run
python ..\flicker_check.py | Select-Object -First 1
Pop-Location
python (Join-Path $root "runs\seam_check.py") $run
