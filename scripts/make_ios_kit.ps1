# Copies everything the Mac needs for the iOS port (docs\IOS_HANDOFF.md) to a folder, e.g. a
# flash drive: the project and the SDK (with their git history, without build output), the game's
# files, DLC (installed, and the original packages) and codegen inputs, and copies of the two saves.
# About 11 GB; format the drive exFAT, and keep the destination path short (git on Windows cannot
# read the SDK's deepest submodule files past 260 characters; the Mac has no such limit).
# Usage: .\scripts\make_ios_kit.ps1 -Destination E:\TDU2-iOS
param([Parameter(Mandatory = $true)] [string] $Destination)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (Get-Process tdu2 -ErrorAction SilentlyContinue) { "Close the game first (its saves and logs are in use)."; return }
New-Item -ItemType Directory -Force $Destination | Out-Null

function Copy-Tree([string] $from, [string] $to, [string[]] $excludeDirs = @(), [string[]] $excludeFiles = @()) {
  # Plain full paths: robocopy compares /XD paths as written, so "root\.\runs" would never match.
  $source = [IO.Path]::GetFullPath((Join-Path $root $from)).TrimEnd('\')
  $target = [IO.Path]::GetFullPath((Join-Path $Destination $to)).TrimEnd('\')
  "copying $from"
  $args = @($source, $target, "/E", "/NFL", "/NDL", "/NJH", "/NJS", "/NP", "/R:1", "/W:1")
  if ($excludeDirs) { $args += "/XD"; $args += $excludeDirs | ForEach-Object { Join-Path $source $_ } }
  if ($excludeFiles) { $args += "/XF"; $args += $excludeFiles }
  & robocopy @args | Out-Null
  if ($LASTEXITCODE -ge 8) { throw "copying $from failed (robocopy $LASTEXITCODE)" }
}

# The project repository: its git history, docs and scripts (the big folders follow on their own).
Copy-Tree "." "." @("tdu2-v4", "tools", "game", "game_v4", "dlc_installed", "dlc_extract", "runs",
                    "dump", "DLCS", "tdu2", "tdu2-sg", "xenia canary") @("*.iso", "*.log")
Copy-Tree "tdu2-v4" "tdu2-v4" @("out")
Copy-Tree "tools\shiftglue-sdk" "tools\shiftglue-sdk" @("out") @("*.log")
Copy-Tree "game_v4" "game_v4"
Copy-Tree "game" "game"
Copy-Tree "dlc_installed" "dlc_installed"
Copy-Tree "DLCS" "DLCS"   # the original DLC packages off the console, kept as a backup
Copy-Tree "runs\play360\user" "saves\play360\user"
Copy-Tree "runs\play\user" "saves\play\user"

# The repository's own small tracked files inside the folders left out above (older projects,
# helper scripts in runs\), so git on the Mac sees a clean tree.
"copying the remaining tracked files"
Push-Location $root
foreach ($file in (git ls-files)) {
  $target = Join-Path $Destination $file
  if ((Test-Path -LiteralPath $file) -and -not (Test-Path -LiteralPath $target)) {
    New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
    Copy-Item -LiteralPath $file $target
  }
}
Pop-Location

$size = (Get-ChildItem $Destination -Recurse -File -Force | Measure-Object Length -Sum).Sum
"done: {0:N1} GB in {1}. Start with docs\IOS_HANDOFF.md." -f ($size / 1GB), $Destination
exit 0  # robocopy's own codes 1-7 mean success; do not pass them on
