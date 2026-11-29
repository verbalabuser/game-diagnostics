# Windows build setup and first gate

Use a Windows 11 x64 development machine or VM for this gate. This project is
configured for Visual Studio 2022, the 10.0.26100 SDK family, and the matching
26100 WDK family. `WindowsTargetPlatformVersion` is `10.0.26100.0` in the
projects; the SDK and WDK build numbers must match, though their QFE revisions
may differ. Microsoft lists WDK 26100.6584 as the VS2022 option.

## Install

1. Install Visual Studio 2022 version 17.11 or newer with **Desktop development
   with C++** and the MSVC v143 x64 toolset.
2. In Visual Studio Installer, add the **Windows Driver Kit** individual
   component to install its VS extension and project integration.
3. Install a Windows SDK in the 10.0.26100 family and a WDK in the same 26100
   family. Confirm that the driver project opens without a missing-toolset
   warning.
4. Open a **Developer PowerShell for VS 2022** in this repository directory.

Microsoft references: [WDK installation](https://learn.microsoft.com/en-us/windows-hardware/drivers/download-the-wdk),
[supported WDK versions](https://learn.microsoft.com/en-us/windows-hardware/drivers/other-wdk-downloads).

## Build and run

```powershell
msbuild .\GameDiagnostics.sln /m /p:Configuration=Debug /p:Platform=x64
msbuild .\GameDiagnostics.sln /m /p:Configuration=Release /p:Platform=x64
.\build\Debug\CommonTests.exe
.\build\Release\CommonTests.exe
.\build\Debug\SimHost.exe
.\build\Debug\Viewer.exe
```

All user-mode programs link the C runtime statically, so they run on a
machine without Visual Studio.

## Simulator and telemetry (Phase 5)

```powershell
.\build\Release\TelemetryTests.exe          # headless integration tests, ~8 s
.\build\Release\SimHost.exe                 # Ctrl+C to stop
.\build\Release\Viewer.exe                  # in a second window
```

`SimHost.exe` options: `--seed N` (default 1), `--entities 0..256` (64),
`--rate 1..60` snapshots per second (30), `--pipe NAME`
(`GdDiagLab.Telemetry`), `--duration SECONDS`. `--headless-ticks N` runs the
simulation without a pipe and prints a checksum; the same seed and tick count
always print the same checksum (Debug and Release agree). Exit codes: 0
clean, 2 pipe already in use (another SimHost), 64 bad arguments.

The viewer panel shows the link state, snapshots received/dropped/malformed,
entity count, simulation tick, and snapshot age ("stale" above 500 ms). It
reconnects on its own when SimHost restarts.

The viewport (Phase 6) draws the simulator's camera view, letterboxed to its
aspect ratio and interpolated between the two newest snapshots. Keys: F1
boxes, F2 labels, F3 health bars, F4 team filter (all/red/blue), F5
targeting debug layer, F6 panel full/compact/hidden, F8 re-probe the driver.
The cyan ring is the virtual reticle: it eases toward the entity nearest the
view axis inside a 15 degree cone (within 150 m, matching the F4 filter). Run SimHost and the viewer as the
same user; the pipe admits only that user and SYSTEM, and one viewer at a time. `CommonTests.exe`
also tests the driver's request validation (`driver/gd_validate.c`) without
loading the driver. `DriverSmoke.exe --expect-absent` can run on any machine;
every other driver test, and installing the driver at all, happens only in the
test VM. See [driver-testing.md](driver-testing.md).

Record the exact Visual Studio, SDK, WDK, and Windows versions and the build
results in `PROGRESS.md`. Any compiler or linker error blocks the Phase 2 gate.
