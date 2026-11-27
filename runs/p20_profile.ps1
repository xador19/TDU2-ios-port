param([string]$Name = "p20_prof1", [string[]]$More = @(), [int]$SampleAt = 36, [int]$Seconds = 8,
      [string]$Project = "tdu2-sg", [string]$Save = "runs\play\user")
# A v2 street run (4K) with the sampler on the GPU Commands thread.
$root = Split-Path -Parent $PSScriptRoot
if (Get-Process tdu2 -ErrorAction SilentlyContinue) { "tdu2 already running"; return }
$extra = @()
if ($Project -eq "tdu2-v4") { $extra += @("--tdu2_dlc_root=`"$root\dlc_installed`"", "--xam_drive_type=1") }
$extra += @("--resolution_scale=3", "--pinyon_shift_fh1_render_fps_limit=120", "--host_present_fps_limit=0",
  "--pinyon_shift_fh1_source_presentation=true", "--clear_memory_page_state=false", "--tdu2_record",
  "--native_v2") + $More
$job = Start-Job -ScriptBlock {
  param($root, $name, $extra, $project, $save)
  & "$root\scripts\boot_capture.ps1" -Name $name -Project $project -Plugin fh1 -Backend vulkan -Save $save `
    -AutoAdvance 24 -Shots @(50) -Extra $extra | Out-Null
} -ArgumentList $root, $Name, $extra, $Project, $Save
Start-Sleep -Seconds $SampleAt
foreach ($t in @("GPU Commands", "RenderThread")) {
  "==== $t ===="
  & "$root\tools\sampler\sampler.exe" tdu2.exe $t $Seconds 40
}
Wait-Job $job | Out-Null
Receive-Job $job | Out-Null
"==== fps ===="
Get-ChildItem "$root\runs\$Name\tdu2*.log" | ForEach-Object {
  Select-String -Path $_.FullName -Pattern "TDU2 guest fps" | Select-Object -Last 4 | ForEach-Object { $_.Line }
}
