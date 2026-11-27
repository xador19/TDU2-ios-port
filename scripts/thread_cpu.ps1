# Samples per-thread CPU time of the running tdu2 process over a window and
# prints the busiest threads (percent of one core).
# Usage: thread_cpu.ps1 [-Seconds 5] [-Top 15]
param([int] $Seconds = 5, [int] $Top = 15)
$p = Get-Process tdu2 -ErrorAction Stop
$before = @{}
foreach ($t in $p.Threads) { try { $before[$t.Id] = $t.TotalProcessorTime.TotalMilliseconds } catch {} }
Start-Sleep -Seconds $Seconds
$p.Refresh()
$rows = foreach ($t in $p.Threads) {
    try {
        $ms = $t.TotalProcessorTime.TotalMilliseconds
        $prev = if ($before.ContainsKey($t.Id)) { $before[$t.Id] } else { 0 }
        [pscustomobject]@{ Tid = $t.Id; Percent = [math]::Round(($ms - $prev) / ($Seconds * 10), 1) }
    } catch {}
}
$rows | Sort-Object Percent -Descending | Select-Object -First $Top | Format-Table -AutoSize
"total: " + [math]::Round(($rows | Measure-Object Percent -Sum).Sum, 1) + "% of one core"
