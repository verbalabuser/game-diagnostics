# Game Diagnostics Lab

An original Windows 11 x64 project for studying game telemetry, 3D projection,
diagnostic rendering, and a small KMDF device interface in an isolated lab. The
simulator owns and publishes its state; the viewer consumes that state through a
versioned named-pipe protocol.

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
no leaks (see [docs/performance.md](docs/performance.md)). Phase 9 is
complete: the driver passed a multi-threaded stress run under Driver
Verifier, and setup, debugging, and limitations are documented. All nine
phases are complete.

## Documentation

- [docs/windows-build.md](docs/windows-build.md): toolchain, build, running SimHost and the viewer
- [docs/vm-setup.md](docs/vm-setup.md): creating the test VM
- [docs/driver-testing.md](docs/driver-testing.md): driver gate procedures
- [docs/debugging.md](docs/debugging.md): WinDbg dump analysis and live kernel debugging
- [docs/performance.md](docs/performance.md): measurement tools and how to read them
- [docs/known-limitations.md](docs/known-limitations.md): scope limits and untested areas See [PROGRESS.md](PROGRESS.md) for gates,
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

The driver will identify itself and respond to a bounded challenge request.

## Counter-Strike 1.6 recorded-demo analysis

The first demo milestone adds `Cs16DemoInspect`, a command-line reader for
GoldSrc `.dem` metadata. It checks the file header and track directory and
prints the map, protocol versions, checksum, track descriptions, durations,
and frame counts. On Windows, build `GameDiagnostics.sln` for x64 and run:

```powershell
.\build\Release\Cs16DemoInspect.exe "C:\path\to\recorded.dem"
```

The reader requires a completed Counter-Strike 1.6 recording with a demo
directory. It does not decode frame/network messages yet, so entity replay in
Viewer remains a future milestone. The simulator remains the viewer's current
telemetry source. The driver remains diagnostic-only.
