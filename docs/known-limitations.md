# Known limitations

Recorded at the end of Phase 9. Each item is a deliberate scope limit or a
verified gap, not a known defect.

## Driver (`GdDiag.sys`)

- Test-signed only. It loads only on machines with test signing on and
  Secure Boot off; it is not suitable for, and must not be installed on,
  a normal or production system.
- Non-PnP control device installed as a manual (demand-start) service; no
  INF, catalog, or Driver Store packaging.
- Two IOCTLs (`QUERY_INFO`, `ECHO`). The default queue is sequential, so
  requests are serialized; this is intended for a diagnostics device.
- `GD_DRIVER_BUILD_ID` is a fixed constant (20261129), not stamped per
  build.
- Tested on one VM (Hyper-V, Windows 11 26H2 build 26300); no ARM64 build.
- WinDbg procedures in `docs/debugging.md` are documented but have not been
  exercised end to end, because no gate run produced a bug check.
- The Phase 9 stress run under Driver Verifier is confirmed; the KMDF
  verifier was enabled per the procedure, but its registry state was not
  captured during that run.

## Telemetry

- One viewer at a time (single pipe instance); a second viewer sees
  "SimHost busy".
- Same user only: the pipe DACL admits the current user and SYSTEM. A
  viewer run as another user, or in some cases elevated vs. not, may be
  refused; run both at the same elevation.
- Little-endian x64 wire format; no compression or authentication beyond
  the local DACL.
- The arena size is not part of the protocol; the viewer draws the ground
  grid for the default 100 x 100 arena.

## Simulation and determinism

- Deterministic for the same seed, entity count, tick count, and binary.
  Debug and Release of this MSVC build agree (checksum `4dc4820a989b788c`,
  seed 7, 3600 ticks); other compilers or floating-point modes are not
  guaranteed to.

## Viewer

- The settings file (`%LOCALAPPDATA%\GameDiagnosticsLab\settings.ini`) and
  key rebinding described in `ARCHITECTURE.md` are not implemented; keys
  are fixed (F1-F6, F8) and options reset at start.
- Label overlap culling estimates text width from character count, so a few
  labels can still touch at long range.
- Targeting aims at the entity centre and smooths the reticle in screen
  space (NDC), not angularly.
- Frame pacing uses a high-resolution timer at the monitor's refresh rate,
  not a vsync-blocking swap chain; no tearing was observed with DWM, but a
  flip-model swap chain would be needed for exclusive-fullscreen use.
- Display scaling verified at 100, 125, 150, and 200% on one 1920x1080
  monitor; mixed-DPI multi-monitor setups are not tested.

## Measurements

- Performance numbers (`PROGRESS.md`, Phase 8) come from one host
  (i9-14900K, 60 Hz 1080p); slower machines were not measured.
- The portable check (`scripts/check-portable.sh`, GCC on WSL) covers only
  platform-independent code; the driver, pipe transport, SimHost, and
  viewer are Windows-only.
