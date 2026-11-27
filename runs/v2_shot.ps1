# Usage: runs\v2_shot.ps1 -Name X [-Extra @(...)] [-Scale 3]: a native v2 street capture at 55 s,
# then the horizon brightness and a compare sheet against p13_ref (runs\X\compare.png).
param([Parameter(Mandatory)] [string] $Name, [string[]] $Extra = @(), [int] $Scale = 3)
Set-Location (Split-Path -Parent $PSScriptRoot)
$x = @("--resolution_scale=$Scale", "--pinyon_shift_fh1_render_fps_limit=120", "--host_present_fps_limit=0",
       "--pinyon_shift_fh1_source_presentation=false", "--tdu2_record=true", "--native_v2=true") + $Extra
& .\scripts\boot_capture.ps1 -Name $Name -Project tdu2-sg -Backend vulkan -Save runs\play\user -AutoAdvance 24 -Shots @(55) -Extra $x | Out-Null
Start-Sleep 2
Get-Content runs\$Name\tdu2*.log | Select-String "guest fps" | Select-Object -Last 2 | ForEach-Object { $_.Line.Substring([Math]::Max(0, $_.Line.Length - 22)) }
Set-Location runs
python horizon_check.py $Name\shot_055s.png
python -c @"
from PIL import Image
ref=Image.open('p13_ref/shot_055s.png').convert('RGB').crop((0,0,3840,2160))
v2=Image.open('$Name/shot_055s.png').convert('RGB')
v2=v2.crop((0,0,3840,2160))
sheet=Image.new('RGB',(1200,560))
sheet.paste(ref.crop((1350,880,2450,1180)).resize((600,164)),(0,0)); sheet.paste(v2.crop((1350,880,2450,1180)).resize((600,164)),(600,0))
sheet.paste(ref.resize((600,338)),(0,180)); sheet.paste(v2.resize((600,338)),(600,180))
sheet.save('$Name/compare.png')
"@
