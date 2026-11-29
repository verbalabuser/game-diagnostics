# Performance measurement (Phase 8)

All measurements run on the development host; no driver or VM is needed.
Use the Release build and keep the viewer in front.

## Tools

| Tool | What it measures |
| --- | --- |
| `build\Release\TelemetryBench.exe` | Simulation step and snapshot cost, encode and decode+validate cost for a 256-entity snapshot, pipe delivery latency (writer before `WriteFile` to reader after decode) unpaced and at 30/60 messages per second, unpaced throughput. |
| `Viewer.exe --stats PATH` | One CSV row per second: frames, fps, render-time p50/p95/max, frame-interval p95/max, handles, GDI and USER objects, working set, private bytes, snapshots/dropped/malformed, telemetry age, entity count. |
| `Viewer.exe --fullscreen --exit-after SECONDS` | Borderless window covering the primary monitor (1920x1080 here); clean timed exit. Esc leaves fullscreen when no timer is set. |
| SimHost exit summary | Tick-lateness and send-time histograms (<0.5, <1, <2, <4, <8, <16, <32, >=32 ms), skipped ticks. |
| `scripts\perf-run.ps1 -Seconds N -Entities N` | Runs SimHost and the fullscreen viewer together, samples SimHost handles/memory/CPU every 10 s, and writes `build\perf\<timestamp>\` with `viewer.csv`, `simhost.csv`, `simhost.log`, and `summary.txt`. |

## How to read the results

- Frame pacing: fps should equal the display refresh rate; frame-interval
  p95 near one refresh period (16.7 ms at 60 Hz).
- Render time: well under the period leaves headroom for larger windows.
- Leaks: handles, GDI/USER objects, and private bytes should be flat from
  the first steady row to the last.
- Telemetry: 0 dropped and 0 malformed; age stays below one snapshot
  interval plus a frame (about 33 + 17 ms at 30 snapshots per second).
- SimHost: no skipped ticks and tick lateness well under one tick (16.7 ms).
