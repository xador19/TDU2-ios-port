# Starts TDU2 v4 (all DLC, native renderer v2, 4K/120) for playing on the main monitor, on the
# user's 360 save. Progress is saved in place (runs\play360\user).
param([switch] $NoV2, [string[]] $Extra = @())  # -Extra: more launch options
$root = Split-Path -Parent $PSScriptRoot
if (Get-Process tdu2 -ErrorAction SilentlyContinue) { "tdu2 is already running"; return }
$user = Join-Path $root "runs\play360\user"
$log = Join-Path $root "runs\play360\tdu2.log"
New-Item -ItemType Directory -Force $user | Out-Null
$env:TDU2_GPU_BACKEND = "vulkan"
$exe = Join-Path $root "tdu2-v4\out\build\win-amd64-release\tdu2.exe"
# The settings menu (F1, Back+Start) owns the render resolution and the frame rate limit in
# tdu2.toml next to the exe (launch options would override it): 4K at 120 the first time.
$config = Join-Path (Split-Path $exe) "tdu2.toml"
$text = if (Test-Path $config) { Get-Content $config -Raw } else { "" }
$seed = ""
if ($text -notmatch '(?m)^\s*resolution_scale\s*=') { $seed += "resolution_scale = 3`n" }
if ($text -notmatch '(?m)^\s*pinyon_shift_fh1_render_fps_limit\s*=') {
  $seed += "pinyon_shift_fh1_render_fps_limit = 120`n"
}
if ($seed) { [IO.File]::WriteAllText($config, $seed + $text) }
$args = @("--game_data_root=`"$root\game`"", "--user_data_root=`"$user`"", "--log_file=`"$log`"",
          "--log_level=info", "--gpu_plugin=fh1",
          "--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1",
          "--host_present_fps_limit=0", "--pinyon_shift_fh1_source_presentation=true",
          "--clear_memory_page_state=false")
if (-not $NoV2) { $args += @("--tdu2_record", "--native_v2") }
$args += $Extra
Start-Process -FilePath $exe -ArgumentList $args -WorkingDirectory (Split-Path $log) | Out-Null
"started"
