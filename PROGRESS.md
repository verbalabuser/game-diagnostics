# Progress and gates

Updated: 2026-11-30

| Phase | Deliverable | Exit gate | State |
| --- | --- | --- | --- |
| 1. Requirements and architecture | Scope, contracts, stack, layout, roadmap | Documents agree on boundaries and measurable criteria | Complete |
| 2. Environment and structure | VS solution, WDK project, user-mode targets, shared headers | All minimal targets build for x64 Debug and Release on Windows | Complete |
| 3. Basic kernel driver | KMDF control device, access policy, `QUERY_INFO`/`ECHO` | VM load/unload and negative IOCTL tests pass | Complete |
| 4. User-mode communication | RAII device client and diagnostics view | Connect, query, handle denial/absence, repeated open/close | Complete |
| 5. Simulation and telemetry | Deterministic entities, camera, local pipe protocol | Headless snapshot, schema, and reconnect tests pass | Complete |
| 6. Visualization | Dedicated D2D viewport and ESP-style annotations | Projection/clip tests and visual checks at multiple DPI settings | Complete |
| 7. Targeting mathematics | Selection, FOV, smoothing, debug drawing | Deterministic math and behavior tests pass | Complete |
| 8. Performance | Profiling and measured optimization | 60 fps target at 1080p/256 entities or documented limit | Complete |
| 9. Testing and documentation | VM stress, Verifier, WinDbg guide, setup docs | Clean test run, reproducible setup, known limitations recorded | Complete |
| 10.1 Recorded-demo metadata | Bounded GoldSrc header/directory parser and inspection CLI | Portable Debug/Release tests, malformed-input checks | Portable gate passed; Windows gate pending |

## Recorded-demo analysis extension

- Added `goldsrc_demo` to the common library and `Cs16DemoInspect` to the
  Visual Studio solution. The parser reports map, protocol, checksum, and
  track metadata from completed `cstrike` protocol-5 `.dem` files.
- Added synthetic valid and malformed file tests, including bad magic,
  protocol, game directory, missing directory, out-of-range directory,
  excessive track count, invalid track bounds, and truncated header.
- On Linux, `bash scripts/check-portable.sh` passes in Debug and Release:
  253 `CommonTests` checks in each configuration; the CLI also compiles in
  each configuration. Baseline was 237 checks.
- Windows x64 solution builds and a real Steam CS 1.6 recording have not been
  tested for this extension yet. The CLI has no frame or entity decoding;
  Viewer still receives SimHost snapshots only. The diagnostic driver is
  unchanged.

## Phase 1 decisions

- The simulator is the only authority for entity state and camera matrices.
- Telemetry uses a bounded, versioned local named pipe.
- The driver is an optional KMDF diagnostic device with an admin-only API.
- The viewer uses a dedicated viewport and a virtual targeting reticle.
- All source will be original; no Zodiak source code is imported.

## Phase 1 validation

- [x] Components and data flow specified.
- [x] Wire boundaries and ownership specified.
- [x] Coordinate and projection conventions specified.
- [x] Security, error handling, and VM test strategy specified.
- [x] Thread ownership, settings, shortcuts, and diagnostics specified.
- [x] Phase gates defined.
- [ ] Compile check: not applicable until Phase 2 creates source targets.

## Phase 2 work and evidence

- [x] Added a VS2022 solution with C++20 common, simulator, viewer, test, and C/KMDF driver projects.
- [x] Added C-compatible, versioned driver and telemetry headers with ABI size checks.
- [x] Added minimal app entry points, a protocol validator, and a non-PnP KMDF entry/unload scaffold.
- [x] Added `docs/windows-build.md` and a portable GCC smoke check.
- [x] GCC 14.2.0 Debug and Release builds passed for both app scaffolds, the
  shared protocol validator, and C/C++ ABI smoke checks.
- [x] Parsed all five Visual Studio project XML files and checked solution
  references, source paths, and x64 Debug/Release configuration entries.
- [x] Build and run x64 Debug and Release in VS2022 with the 26100 SDK/WDK pair.
- [x] Record exact Windows, Visual Studio, SDK, and WDK versions and fix any build errors.

### Windows build gate (2026-11-29)

| Component | Version |
| --- | --- |
| Windows | Windows 11 Pro x64, 26H2, build 26300.9974 |
| Visual Studio | Community 2022 17.14.45 (17.14.37906.3) |
| MSBuild | 17.14.60.43110 |
| MSVC toolset | 14.44.35207 (with x64 Spectre-mitigated libraries) |
| Windows SDK | 10.0.26100.9457 (headers in `Include\10.0.26100.0`) |
| WDK | 10.0.26100.6584 (package 10.1.26100.6584), with the VS WDK component |

Results from Developer PowerShell for VS 2022:

- `msbuild .\GameDiagnostics.sln /m /p:Configuration=Debug /p:Platform=x64`: exit 0.
- `msbuild .\GameDiagnostics.sln /m /p:Configuration=Release /p:Platform=x64`: exit 0.
- `.\build\Debug\CommonTests.exe`: exit 0.
- `.\build\Release\CommonTests.exe`: exit 0.
- `GdDiag.sys` is test-signed in both configurations. Inf2Cat is skipped
  because the non-PnP driver has no INF.

Build fixes found by the gate:

- `include/gd_driver_protocol.h` no longer includes `<stdint.h>` under
  `_KERNEL_MODE`. The WDK kernel CRT has no such header, and MSVC's user-mode
  one conflicts with `km\crt\crtdefs.h` (C4083/C4005 promoted by `/WX`). The
  header defines the fixed-width types it uses instead.
- `driver/GdDiag.vcxproj` sets `DriverSign/FileDigestAlgorithm` to `sha256`,
  because SignTool in this WDK requires an explicit `/fd`.

## Phase 3 work and evidence

- [x] `driver/device.c`: non-PnP control device `\Device\GdDiag` with symbolic
  link `\DosDevices\GdDiag`, protected SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`,
  `FILE_DEVICE_SECURE_OPEN`, buffered I/O, sequential default queue. Every
  failure path unwinds (init freed or device deleted).
- [x] `QUERY_INFO` and `ECHO` with exact length, size-field, and major-version
  checks; unknown codes return `STATUS_INVALID_DEVICE_REQUEST`; every request
  completes once with an exact byte count. The echo request is copied before
  validation because buffered input and output share one buffer.
- [x] Request rules documented in `include/gd_driver_protocol.h`, implemented
  once in `driver/gd_validate.c`, and compiled into both the driver and
  `CommonTests`.
- [x] `CommonTests`: 38 checks pass in Debug and Release (telemetry header,
  `QUERY_INFO`/`ECHO` length, size-field, and version rules, response fill).
- [x] `tests/driver_smoke` (`DriverSmoke.exe`): positive, negative, access,
  `--cycles`, `--expect-absent`, and `--expect-denied` modes.
  `--expect-absent` passes on the development host.
- [x] `scripts/install-test-driver.ps1`: refuses unless elevated, in a VM, and
  test signing is on. It was verified to refuse on the development host.
- [x] Debug and Release x64 builds pass; `GdDiag.sys` test-signed; WDK Code
  Analysis on the driver reports no warnings.
- [x] In the VM (2026-11-29, Debug build): install, start, `DriverSmoke.exe`
  (33 checks), `--cycles 1000` (22011 checks), stop + `--expect-absent`
  (1 check), and `-Action Cycle -Count 25` (25 load/unload cycles, 33 + 1
  checks each) all passed with no crash.
- [x] `--expect-denied` from a standard (non-admin) account `gdtest`
  (`runas`), driver running: open failed with `ERROR_ACCESS_DENIED`
  (1 check passed). The temporary account was deleted afterwards.
- [x] Driver Verifier (2026-11-29): `verifier /standard /driver GdDiag.sys`,
  rebooted; `verifier /query` showed flags `0x001209bb` (special pool, IRQL,
  pool tracking, I/O, deadlock, DMA, security, misc, DDI compliance) with
  `GdDiag.sys` in the verification list. `--cycles 1000` (22011 checks) and
  25 load/unload cycles passed with no bug check or Verifier finding. GdDiag
  made no pool allocations of its own; KMDF objects are allocated by the
  framework. Verifier was reset afterwards.

### Test VM

Hyper-V `GdDiag-TestVM`: Generation 2, 4 vCPU, 8 GB static RAM, 64 GB VHDX,
vTPM, Secure Boot off, test signing on, guest Windows 11 build 26300.9457 from
the Microsoft ISO. Checkpoints: `01-fresh-install`, `02-test-mode`. Test
certificate `WDKTestCert` (thumbprint `78DAF906...`) trusted in LocalMachine
Root and TrustedPublisher via `certutil` (`Import-Certificate` returned
E_ACCESSDENIED on this build even when elevated).

## Phase 4 work and evidence

- [x] `src/common/device_status.{hpp,cpp}` (portable): `DriverState`
  (not checked, connected, absent, access denied, incompatible, error),
  Win32-error classification, protocol compatibility check, and panel text.
- [x] `src/common/device_client.{hpp,cpp}`: move-only `UniqueHandle`,
  `DeviceClient` (open/query/echo, exact reply sizes, Win32 error codes, no
  exceptions), and `probe_driver()`, which opens, queries, echoes, and closes
  every time. No handle is held between probes, so `sc stop` is never blocked
  by a running viewer.
- [x] Viewer: Win32 window (per-monitor DPI v2) with a Direct2D/DirectWrite
  diagnostics panel: driver state dot, protocol/build/capabilities, echo
  round trip, probe count and age, telemetry placeholder, render time. A
  `jthread` probes every second outside the render loop; F8 probes at once.
  Closing the window stops and joins the worker.
- [x] All user-mode targets link the static CRT; `Viewer.exe` depends only on
  `d2d1`, `DWrite`, `KERNEL32`, and `USER32`.
- [x] `CommonTests`: 76 checks pass in Debug and Release (adds state
  classification, compatibility, panel text, `UniqueHandle` ownership/move/
  close, unopened `DeviceClient`).
- [x] `DriverSmoke` uses the new client: each cycle also runs `probe_driver`
  and expects connected; `--expect-absent` and `--expect-denied` also expect
  the matching probe state. On the host, `--expect-absent` passes (2 checks).
- [x] Host run: the viewer shows "Driver: not loaded", probes at 1 Hz, renders
  in about 0.6 ms, and exits with code 0 on close.
- [x] VM (2026-11-29, Debug): `--expect-absent` (2 checks) and
  `-Action Cycle -Count 25` passed; every cycle ran `DriverSmoke.exe` with
  the driver loaded (34 checks, including a connected `probe_driver`) and
  `--expect-absent` after unload (2 checks).
- [x] VM: `--cycles 1000` passed (23011 checks, 1000 `probe_driver`
  open/query/echo/close cycles).
- [x] VM: `-Action Stop` succeeded while two elevated viewers were open, and
  `-Action Start` afterwards succeeded: the viewer holds no handle between
  probes.
- [x] VM: `--expect-denied` from the standard user `gdtest` passed
  (2 checks: raw open denied and `probe_driver` reports access denied). The
  same command run by mistake in the admin window failed both checks with the
  probe reporting connected, as expected for an administrator.
- [x] VM: viewer panel observed (reported by the tester): elevated shows
  green "Driver: connected"; after `-Action Stop` gray "Driver: not loaded"
  within about a second; after `-Action Start` connected again; started as
  `gdtest` shows amber "Driver: access denied".

## Phase 5 work and evidence

- [x] Wire contract in `include/gd_telemetry_protocol.h`: snapshot (176 bytes:
  viewport, camera pose, FOV/near/far, row-major view and projection) plus
  0..256 entities (88 bytes: id, team, UTF-8 name <= 32 bytes, health, center,
  dimensions, velocity); HELLO_ACK status (OK, version mismatch, bad request,
  capacity). A full 256-entity snapshot is 22 736 bytes, under the 64 KiB cap.
- [x] `telemetry_codec` (portable): exact-length framing, magic/version/type
  checks, entity limit, non-finite and range checks, strict UTF-8 names (no
  overlongs, surrogates, or controls), unique ids, zero reserved fields.
- [x] `sim_math` and `simulation` (portable): left-handed row-vector math,
  D3D depth 0..1; SplitMix64-seeded entities bouncing in a 100 x 100 arena,
  bounded health cycle, camera orbiting and aimed at the centre; fixed
  1/60 s step. Seed 7 / 3600 ticks gives checksum `4dc4820a989b788c` in both
  Debug and Release.
- [x] `telemetry_pipe` (Windows): message-mode pipe, DACL for SYSTEM and the
  current user, `PIPE_REJECT_REMOTE_CLIENTS`, single instance; overlapped I/O
  bounded by timeouts and a stop event; client uses `SECURITY_IDENTIFICATION`;
  rejected clients receive the ACK before disconnect.
- [x] SimHost: simulation thread on a high-resolution waitable timer (bounded
  catch-up, skipped ticks counted), publisher thread at `--rate`, accepts the
  next viewer after a disconnect, Ctrl+C / `--duration` stop.
- [x] `telemetry_monitor` (Windows): reconnecting reader thread, newest two
  snapshots handed off, received/dropped/malformed/connection counters, stale
  disconnect, last-problem tracking; viewer panel shows it.
- [x] `CommonTests`: 153 checks (adds math, round trip, 30+ malformed-frame
  cases, UTF-8 rules, determinism, arena/health bounds over 2 simulated
  minutes, camera aim).
- [x] `TelemetryTests`: 46 checks against the real `SimHost.exe` and hostile
  in-process servers (version mismatch, capacity, bad request, busy second
  viewer, duplicate SimHost exit 2, crash + automatic reconnect, 10 viewer
  restarts, clean `--duration` exit, NaN snapshot, 70 000-byte message, silent
  server, sequence gaps, prompt shutdown). Passed 3 consecutive runs (~8 s).
- [x] Live host run: viewer shows connected, 30 snapshots/s, 0 dropped,
  64 entities; after SimHost is killed it shows "waiting for SimHost" with
  the last data marked stale; the viewer exits with code 0.

## Repository

- [x] Git repository initialised on `main`; baseline commit for Phases 1-5.
  `.gitattributes` keeps `*.sh` LF and Visual Studio/PowerShell files CRLF.
- [x] `scripts/check-portable.sh` under WSL 2 Ubuntu (kernel 6.18, GCC/G++
  15.2.0, `-Wall -Wextra -Werror -pedantic`), 2026-11-29: Debug and Release
  pass, exit code 0. CommonTests runs 187 checks there (the 11 Win32 handle
  checks are Windows-only); the C ABI smoke test passes.

## Phase 6 work and evidence

- [x] `scene_view` (portable): letterboxing to the simulator's aspect,
  NDC-to-viewport mapping, point visibility against the full clip volume,
  near-plane segment clipping, box-to-rectangle projection that clips each
  of the 12 box edges at the near plane before forming the 2D rectangle and
  then intersects it with the viewport, shortest-path angle interpolation,
  interpolation alpha (render one snapshot interval behind), and frame
  interpolation by entity id with far-to-near sorting.
- [x] `CommonTests`: 198 checks (adds letterbox, screen mapping, centre/edge/
  behind/near/far points, near-clipped segments, fully visible, camera-
  straddling, behind, off-screen, and edge-clipped boxes, angle seam,
  alpha, interpolation by id with missing/new entities).
- [x] Viewer viewport: letterboxed Direct2D scene with ground grid and arena
  border, team-coloured entity wireframes, annotation boxes (F1), labels with
  name and distance, nearest-first with overlap culling (F2), health bars
  (F3), team filter all/red/blue (F4), and a stale-telemetry banner.
- [x] Frame pacing: the HWND render target does not wait for vertical blank
  under DWM (measured 371-399 fps, ~50% of a core; `DwmFlush` did not
  block here), so frames are scheduled on a high-resolution waitable timer
  at the monitor refresh rate, waited on by the message loop.
- [x] Host measurement (Release, 1280x720 window, 100% scaling): 256
  entities at 59 fps, 2.8 ms render per frame, about 14% of one core; 0
  dropped, 0 malformed snapshots; viewer exits with code 0.
- [x] 150% (DPI 144) on a 1920x1080 display: a running viewer picked up the
  change live (`WM_DPICHANGED`), and a freshly started one opened at the
  right size; text and lines sharp, no clipped text, letterboxing correct,
  59 fps, 0 dropped.
- [x] 200% (DPI 192): rendering correct, but the 1280x720-DIP window did not
  fit the 960x492-DIP work area and the panel hid a third of the scene.
  Fixed: the initial window is capped at 90% of the monitor work area, and
  F6 cycles the panel full / compact (2 lines) / hidden. Rechecked at 200%.
- [x] 125% (DPI 120): window 1618x918 px fits; text sharp and unclipped,
  letterboxing correct, 58 fps, 0 dropped; exit code 0.

## Phase 7 work and evidence

- [x] `targeting` (portable): angular offset between the view axis and an
  entity, cone selection by half-angle (15 degrees), range (150 m), and the
  F4 team filter; ordering by angle, then distance, then id with explicit
  tolerances, so the choice is stable; time-based smoothing
  `alpha = 1 - exp(-lambda * dt)`; a reticle smoother in NDC that returns
  to the centre without a target and keeps a bounded 90-point trail.
  Operates on the viewer's own interpolated frame and generates no OS input.
- [x] `CommonTests`: 231 checks on Windows, 220 portable under GCC (adds
  angle cases, cone/range/behind/at-camera exclusion, angle and distance
  ties, id tie-break with mirror angles, team filter, determinism, alpha
  composition, equal results at 30/60/144 Hz matching the analytic value,
  return to centre, trail order and bound, NDC projection).
- [x] Viewer: cyan virtual reticle always drawn; F5 debug layer with the
  cone's screen circle (radius `tan(half_angle) * y_scale * height / 2`),
  candidate vectors, selected-target ring with angular error and distance,
  and the reticle trail; panel shows target, angle, distance, and
  candidate count.
- [x] Host run (Release, 128 entities, F5 on): 59 fps, 1.6-1.7 ms per frame,
  about 10% of one core; target switches observed with the reticle easing
  between targets; viewer exits with code 0.

## Phase 8 work and evidence

Host: Intel Core i9-14900K, 32 GB, Windows 11 26H2 build 26300, 1920x1080
at 60 Hz, 125% scaling, Release build. Method and tools: `docs/performance.md`.

- [x] Instruments: `Viewer --stats/--fullscreen/--exit-after` (per-second
  CSV of frame/render percentiles, handles, GDI/USER objects, memory,
  telemetry); SimHost tick-lateness and send-time histograms;
  `TelemetryBench`; `scripts/perf-run.ps1`; `perf_stats` (percentile,
  histogram) with 17 unit checks.
- [x] Micro/transport benchmarks (`TelemetryBench`): simulation step 2.27 us
  per tick and snapshot build 2.28 us at 256 entities; encode 3.0 us and
  decode+validate 9.8 us for the 22 736-byte snapshot; pipe delivery
  p50/p99/max 44-47/106-108/121-130 us at 30 and 60 msg/s; unpaced
  68 000 messages/s (1.5 GB/s).
- [x] Measured defect and fix: frames were scheduled one period after each
  frame's start, so timer overshoot accumulated and the viewer ran at
  58.7 fps on a 60 Hz display (worst interval 21.0 ms). Scheduling on a
  fixed cadence of deadlines gives 60.0 fps (worst 17.6 ms in 30 s).
- [x] 10-minute soak, 1920x1080 fullscreen, 256 entities, 30 snapshots/s:
  - fps avg 60.0, minimum second 59.9; render p50 2.70 ms, p95 2.85 ms
    (worst second 3.20 ms), worst single frame 6.0 ms; frame interval p95
    17.1 ms, worst 19.9 ms.
  - Telemetry 17 985 snapshots, 0 dropped, 0 malformed; age at render avg
    18.4 ms, worst 27.3 ms.
  - Viewer handles 379-387 (no drift), GDI 8, USER 18-19. Private bytes
    rose once from 67.7 to 68.9 MB between minutes 1 and 2 (glyph and
    layout caches as new label strings appear) and were flat afterwards
    (-17 KB/min over the last 5 minutes): no leak.
  - SimHost: 36 900 ticks, 0 skipped; tick lateness mean 0.31 ms, max
    1.40 ms (99.7% under 1 ms); send time mean 13 us, max 147 us; handles
    80-82, private bytes ~1 MB flat; 1.67 CPU seconds in 10 minutes.
  - Both processes exited with code 0.
- [x] Result: the 60 fps at 1080p / 256 entities target is met with about
  83% of the frame budget unused; no further optimization is justified by
  these measurements.

## Phase 9 work and evidence

- [x] `DriverSmoke --stress S --threads N` (randomized valid/invalid IOCTL
  mix with open/close churn) and `install-test-driver.ps1 -Action
  WdfVerifierOn/Off`.
- [x] Docs: `docs/vm-setup.md` (reproducible VM setup with pitfalls),
  `docs/debugging.md` (dump analysis and KDNET; not yet exercised),
  `docs/known-limitations.md`, Phase 9 procedure in `docs/driver-testing.md`.
- [x] VM stress run (2026-11-29, Debug driver, **without Driver Verifier**:
  `verifier /query` reported no verified drivers): 8 threads x 300 s,
  62 692 288 requests (208 974/s), 979 567 opens, 0 open failures, 0
  mismatches, post-stress probe connected (4 checks); `--cycles 1000`
  23 011 checks; 50 load/unload cycles (34 + 2 checks each); no crash.
- [x] VM stress run under Driver Verifier (2026-11-29, Debug driver):
  `verifier /query` before and after showed flags `0x001209bb` (special
  pool, IRQL, pool tracking, I/O, deadlock, DMA, security, misc, DDI
  compliance) with `GdDiag.sys` in the verification list. 8 threads x 300 s:
  26 298 176 requests (87 661/s, the expected slowdown under Verifier),
  410 909 opens, 0 open failures, 0 mismatches, post-stress probe connected
  (4 checks); no bug check, no Verifier finding; GdDiag made no pool
  allocations of its own. Verifier was reset afterwards.
- [x] KMDF verifier: enabled with `-Action WdfVerifierOn` per the procedure;
  the module's `load: 2` count is consistent with the required driver
  restart, but the `reg query` confirming `VerifierOn`/`VerifyOn` was not
  captured. Recorded here as not independently confirmed.
- [x] Gate: clean test run (stress, 1000 cycles, 50 load/unload cycles, and
  stress under Driver Verifier), reproducible setup (`docs/vm-setup.md`),
  known limitations recorded (`docs/known-limitations.md`).

## Status

All nine phases are complete. Remaining ideas are listed in
`docs/known-limitations.md` (settings file and key rebinding, WinDbg
procedures not yet exercised, KMDF-verifier confirmation capture).
