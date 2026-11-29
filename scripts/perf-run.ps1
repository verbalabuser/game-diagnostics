#Requires -Version 5.1
<#
.SYNOPSIS
    Phase 8 soak/performance run: SimHost + fullscreen Viewer for a fixed time.

.DESCRIPTION
    Starts SimHost (N entities) and the Viewer borderless on the primary
    monitor with --stats, samples SimHost's handles and memory every 10 s, and
    writes build\perf\<timestamp>\{viewer.csv, simhost.csv, simhost.log,
    summary.txt}. Needs no driver and no elevation. Keep the viewer window
    in front for representative frame pacing.

.EXAMPLE
    .\scripts\perf-run.ps1 -Seconds 600 -Entities 256
#>
[CmdletBinding()]
param(
    [ValidateRange(10, 86400)] [int]$Seconds = 600,
    [ValidateRange(0, 256)] [int]$Entities = 256,
    [ValidateRange(1, 60)] [int]$Rate = 30,
    [ValidateSet('Debug', 'Release')] [string]$Configuration = 'Release'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$Bin = Join-Path $RepoRoot "build\$Configuration"
$Out = Join-Path $RepoRoot ("build\perf\" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $Out | Out-Null

foreach ($exe in 'SimHost.exe', 'Viewer.exe') {
    if (-not (Test-Path (Join-Path $Bin $exe))) { throw "Missing $Bin\$exe. Build $Configuration first." }
}

# The viewer uses the default pipe name, so make sure no other SimHost holds it.
if (Get-Process SimHost -ErrorAction SilentlyContinue) { throw 'Another SimHost is running; stop it first.' }

$sim = Start-Process (Join-Path $Bin 'SimHost.exe') -PassThru -WindowStyle Hidden `
    -ArgumentList '--entities', $Entities, '--rate', $Rate, '--duration', ($Seconds + 15) `
    -RedirectStandardOutput (Join-Path $Out 'simhost.log')
$null = $sim.Handle  # keep the handle open so ExitCode is available later
Start-Sleep -Milliseconds 500
$viewer = Start-Process (Join-Path $Bin 'Viewer.exe') -PassThru `
    -ArgumentList '--fullscreen', '--stats', ('"' + (Join-Path $Out 'viewer.csv') + '"'), '--exit-after', $Seconds
$null = $viewer.Handle

"t_s,handles,working_set_kb,private_kb,cpu_s" | Set-Content -Encoding ascii (Join-Path $Out 'simhost.csv')
$start = Get-Date
while (-not $viewer.HasExited) {
    Start-Sleep -Seconds 10
    $sim.Refresh()
    if ($sim.HasExited) { break }
    $t = [math]::Round(((Get-Date) - $start).TotalSeconds, 1)
    "$t,$($sim.HandleCount),$([math]::Round($sim.WorkingSet64 / 1KB)),$([math]::Round($sim.PrivateMemorySize64 / 1KB)),$([math]::Round($sim.TotalProcessorTime.TotalSeconds, 2))" |
        Add-Content -Encoding ascii (Join-Path $Out 'simhost.csv')
}
$viewer.WaitForExit()
$viewerExit = $viewer.ExitCode
$sim.WaitForExit(30000) | Out-Null
$simExit = if ($sim.HasExited) { $sim.ExitCode } else { $sim.Kill(); 'killed' }

# ------------------------------------------------------------ summary
$rows = @(Import-Csv (Join-Path $Out 'viewer.csv'))
$steady = @($rows | Select-Object -Skip ([math]::Min(5, [math]::Max(0, $rows.Count - 1))))  # skip warm-up
$simRows = @(Import-Csv (Join-Path $Out 'simhost.csv'))
function Stat($items, $field, $op) {
    $values = @($items | ForEach-Object { [double]$_.$field })
    if ($values.Count -eq 0) { return 'n/a' }
    switch ($op) {
        'min' { ($values | Measure-Object -Minimum).Minimum }
        'max' { ($values | Measure-Object -Maximum).Maximum }
        'avg' { [math]::Round(($values | Measure-Object -Average).Average, 2) }
        'first' { $values[0] }
        'last' { $values[-1] }
    }
}
$last = $rows[-1]
$summary = @"
Phase 8 performance run  $(Get-Date -Format 'yyyy-MM-dd HH:mm')
Duration $Seconds s, $Entities entities, $Rate snapshots/s, $Configuration, viewer fullscreen
Exit codes: viewer $viewerExit, SimHost $simExit

Viewer ($($steady.Count) one-second rows after 5 s warm-up)
  fps                avg $(Stat $steady fps avg)  min $(Stat $steady fps min)
  render ms p50      avg $(Stat $steady render_p50_ms avg)
  render ms p95      avg $(Stat $steady render_p95_ms avg)  worst second $(Stat $steady render_p95_ms max)
  render ms max      worst $(Stat $steady render_max_ms max)
  frame interval p95 avg $(Stat $steady interval_p95_ms avg)  worst $(Stat $steady interval_p95_ms max)
  frame interval max worst $(Stat $steady interval_max_ms max)
  handles            first $(Stat $steady handles first)  last $(Stat $steady handles last)  max $(Stat $steady handles max)
  GDI / USER objects last $(Stat $steady gdi last) / $(Stat $steady user last)  max $(Stat $steady gdi max) / $(Stat $steady user max)
  working set KB     first $(Stat $steady working_set_kb first)  last $(Stat $steady working_set_kb last)  max $(Stat $steady working_set_kb max)
  private KB         first $(Stat $steady private_kb first)  last $(Stat $steady private_kb last)  max $(Stat $steady private_kb max)
  telemetry          $($last.snapshots) snapshots, $($last.dropped) dropped, $($last.malformed) malformed
  telemetry age ms   avg $(Stat $steady age_ms avg)  worst $(Stat $steady age_ms max)

SimHost (sampled every 10 s)
  handles            first $(Stat $simRows handles first)  last $(Stat $simRows handles last)  max $(Stat $simRows handles max)
  working set KB     first $(Stat $simRows working_set_kb first)  last $(Stat $simRows working_set_kb last)
  private KB         first $(Stat $simRows private_kb first)  last $(Stat $simRows private_kb last)
  CPU seconds        $(Stat $simRows cpu_s last)

SimHost log tail
$((Get-Content (Join-Path $Out 'simhost.log') -Tail 4) -join "`n")
"@
$summary | Set-Content -Encoding utf8 (Join-Path $Out 'summary.txt')
$summary
"Results: $Out"
