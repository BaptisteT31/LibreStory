# SPDX-License-Identifier: GPL-3.0-only
# Run in a second PowerShell during the paired studio tests. Only aggregate
# the counters for this checkout's studio.exe, including its display adapter.
param([int]$Seconds=1240,[int]$Interval=15,[switch]$Tiles)
$ErrorActionPreference='Stop'
if ($Interval -lt 2 -or $Seconds -lt $Interval) { throw 'Invalid sample interval' }
$dir=(Resolve-Path "$PSScriptRoot\..\..\build\integrated").Path
$exe=Join-Path $dir 'studio.exe'
$file=Join-Path $dir 'residency.csv'
if ($Tiles) { $file=Join-Path $dir 'residency-tiles.csv' }
'run,elapsed_s,private_bytes,dedicated_bytes,shared_bytes,committed_bytes' |
    Set-Content -LiteralPath $file -Encoding ascii
$clock=[Diagnostics.Stopwatch]::StartNew()
$ids=@{}
while ($clock.Elapsed.TotalSeconds -lt $Seconds) {
    $clients=Get-Process -Name studio -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $exe }
    foreach ($client in $clients) {
        $key=$client.Id
        if (!$ids.ContainsKey($key)) { $ids[$key]=$ids.Count+1 }
        $rows=Get-CimInstance -ClassName Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory -Filter "Name like 'pid_$($key)_%'" |
            Where-Object { $_.Name.StartsWith("pid_$($key)_") }
        if (!$rows -or $client.HasExited) { continue }
        $parts=@($ids[$key],[int]$clock.Elapsed.TotalSeconds,$client.PrivateMemorySize64)
        foreach ($metric in 'DedicatedUsage','SharedUsage','TotalCommitted') {
            $parts+=[int64](($rows | Measure-Object -Property $metric -Sum).Sum)
        }
        ($parts -join ',') | Add-Content -LiteralPath $file -Encoding ascii
    }
    Start-Sleep -Seconds $Interval
}
Get-Content -LiteralPath $file -Tail 2
