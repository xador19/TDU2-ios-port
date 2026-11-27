param([string]$Name, [string[]]$More = @(), [int]$BurstFrames = 500)
# A v4 street run at 4K with native renderer v2 and a frame burst: flashes, fps, GPU busy and v2's stats.
$root = Split-Path -Parent $PSScriptRoot
if (Get-Process tdu2 -ErrorAction SilentlyContinue) { "tdu2 already running"; return }
$extra = @("--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1", "--resolution_scale=3",
  "--pinyon_shift_fh1_render_fps_limit=120", "--host_present_fps_limit=0",
  "--pinyon_shift_fh1_source_presentation=true", "--clear_memory_page_state=false", "--tdu2_record",
  "--native_v2") + $More
# GPU busy % and power every second while the game runs (nvidia-smi).
$gpuLog = "$root\runs\$Name.gpu.csv"
Remove-Item $gpuLog -ErrorAction SilentlyContinue
$smi = Start-Job -ScriptBlock {
  param($log)
  while ($true) {
    nvidia-smi --query-gpu=utilization.gpu,power.draw --format=csv,noheader,nounits | Add-Content $log
    Start-Sleep -Milliseconds 1000
  }
} -ArgumentList $gpuLog
& "$root\scripts\boot_capture.ps1" -Name $Name -Project tdu2-v4 -Backend vulkan -Save "runs\play\user" `
  -AutoAdvance 24 -BurstAt 50 -BurstFrames $BurstFrames -Extra $extra | Out-Null
Stop-Job $smi; Remove-Job $smi
Push-Location "$root\runs\$Name"
"== $Name $($More -join ' ')"
python ..\flicker_check.py 2>&1 | Select-Object -Last 1
Select-String -Path tdu2*.log -Pattern "TDU2 guest fps" | Select-Object -Last 6 | ForEach-Object { ($_.Line -split '\] ')[-1] }
Select-String -Path tdu2*.log -Pattern "Native v2:" | Select-Object -Last 1 | ForEach-Object {
  $l = $_.Line; $i = $l.IndexOf("index data"); if ($i -lt 0) { $i = 0 }; $l.Substring($i) }
Pop-Location
# The street part of the run: from 35 s to 5 s before the end.
$rows = @(Get-Content $gpuLog -ErrorAction SilentlyContinue | ForEach-Object { , ($_ -split ',\s*') })
if ($rows.Count -gt 45) {
  $street = $rows[35..($rows.Count - 6)]
  $busy = @($street | ForEach-Object { [double]$_[0] } | Sort-Object)
  $watts = @($street | ForEach-Object { [double]$_[1] } | Sort-Object)
  "GPU busy median {0}% (p90 {1}%), power median {2:N0} W" -f $busy[[int]($busy.Count / 2)],
    $busy[[int]($busy.Count * 0.9)], $watts[[int]($watts.Count / 2)]
}
