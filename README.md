# Game Diagnostics Lab

An original Windows 11 x64 project for studying game telemetry, 3D projection,
diagnostic rendering, and a small KMDF device interface in an isolated lab. The
simulator owns and publishes its state; the viewer consumes that state through a
versioned named-pipe protocol. No third-party game integration is planned.

## Status

Phases 1 to 3 are complete: the KMDF control device and its
`QUERY_INFO`/`ECHO` IOCTLs pass the VM load/unload, negative IOCTL,
standard-user denial, and Driver Verifier gate. Phase 4 is complete: an RAII
device client and the viewer's Direct2D diagnostics panel, verified in the VM
for connected, absent, access-denied, and stop-while-open cases. Phase 5 is
complete: SimHost runs a deterministic 60 Hz simulation and publishes
validated snapshots over a local named pipe; the viewer reconnects and shows
link health. Phase 6 is complete: the interpolated Direct2D viewport with
annotation boxes, labels, and health bars, checked at 100-200% scaling.
Phase 7 is complete: deterministic target selection in a field-of-view cone
with a time-smoothed virtual reticle and an F5 debug layer. Phase 8 is
complete: 60 fps at 1920x1080 with 256 entities over a 10-minute soak, with
no leaks (see [docs/performance.md](docs/performance.md)). See [PROGRESS.md](PROGRESS.md) for gates,
[ARCHITECTURE.md](ARCHITECTURE.md) for design,
[docs/windows-build.md](docs/windows-build.md) for setup, and
[docs/driver-testing.md](docs/driver-testing.md) for the VM procedure.

## Intended stack

- Windows 11 x64, Visual Studio 2022 (17.11 or newer), matching 26100-family
  Windows SDK and Windows Driver Kit with the Visual Studio WDK component.
- C11-compatible C for the KMDF driver; C++20 for the simulator, viewer, shared
  user-mode code, and tests.
- Win32 and Direct2D/DirectWrite for the viewer; named pipes for telemetry.
- Visual Studio solution and MSBuild. No runtime third-party dependencies.

## Intended workflow

1. Build and run the simulator and viewer as ordinary desktop applications.
2. Run math and protocol tests before adding visual features.
3. Build the driver with the WDK and deploy it only to a disposable Windows 11
   x64 VM configured for test-signed drivers.
4. Run the viewer with elevation only when testing its driver diagnostics page.
   The simulator and visualization remain usable with no driver installed.
5. Run Driver Verifier and analyze failures in WinDbg inside that VM.

Each phase has a build and test gate in [PROGRESS.md](PROGRESS.md). The
portable check (`bash scripts/check-portable.sh`, Linux or WSL with GCC)
builds and runs the platform-independent code and tests; the driver,
SimHost, and viewer need the Windows build.

## Scope

The driver will identify itself and respond to a bounded challenge request. It
will not inspect other processes, read arbitrary memory, intercept input, or
provide a path for game telemetry. Targeting is a visual simulation with a
virtual reticle inside the viewer; it never sends mouse or game input.
