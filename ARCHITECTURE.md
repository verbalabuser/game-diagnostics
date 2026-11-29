# Architecture

## 1. Requirements and boundaries

The lab has three independently testable parts:

```text
SimHost.exe  -- versioned local named pipe -->  Viewer.exe
                                                  |
                                                  | optional, admin-only IOCTLs
                                                  v
                                           GdDiag.sys (KMDF)
```

SimHost creates deterministic entities with positions, dimensions, health,
team, name, and velocity. It owns the authoritative camera and publishes
snapshots through an authorized protocol. Viewer draws the scene and diagnostic
annotations in its own window. The driver is deliberately limited to device
diagnostics: it has no dependency on the simulator or viewer render loop.

Quality requirements: 60 Hz fixed simulation update, up to 256 entities, up to
30 telemetry snapshots/s initially, 60 frames/s viewer target at 1080p, no
unbounded per-frame allocations, and a clean stop with all handles released.
These are initial targets, not claims of measured performance.

## 2. Technology and design decisions

| Area | Choice | Reason |
| --- | --- | --- |
| Driver | KMDF, C source, non-PnP control device | KMDF manages queue/device lifetime; no simulated hardware is needed. |
| Device interface | Named `\\.\GdDiag` control device, buffered IOCTLs | Small, versioned request surface with one bounded buffer per call. |
| Device access | SDDL grants SYSTEM and Administrators; read access required for IOCTLs | Kernel diagnostics require deliberate, elevated access in the VM. |
| Telemetry | Local Windows named pipe with a DACL for the current user and SYSTEM, `PIPE_REJECT_REMOTE_CLIENTS` | The simulator explicitly publishes bounded snapshots to a local peer. |
| Viewer | Win32 window, Direct2D and DirectWrite | Native Windows 2D rendering and text without external libraries. |
| Math | Small C++20 library with explicit matrix convention | Deterministic, unit-testable transforms shared by simulation and viewer. |
| Configuration | Versioned UTF-8 INI-style file with strict parsing and defaults | Human-editable settings without a JSON dependency. |
| Build | VS2022 solution, MSBuild, WDK project for driver | Consistent SDK/WDK configuration and IDE debugging. |

The initial viewer presents a dedicated simulation viewport. It does not attach
an overlay to another process. Rendering stays usable if the optional driver is
absent, stopped, or access is denied.

SimHost runs fixed-timestep simulation and pipe publishing on separate threads.
Viewer keeps Win32 event handling and rendering on its UI thread; a worker reads
the pipe and transfers only the newest two validated snapshots through a
bounded handoff. Driver queries run outside the render loop. All application
handles use scoped C++ owners, and no thread may block UI shutdown indefinitely.
The viewer reports frame time, telemetry age, dropped snapshots, entity count,
and driver connection/status in a diagnostics panel.

Settings live at `%LOCALAPPDATA%\GameDiagnosticsLab\settings.ini`. The parser
rejects unknown versions and invalid numeric ranges, and saving writes a
temporary file before replacing the old one. Defaults work without a file.
Initial shortcuts are F1 for boxes, F2 for labels, F3 for health bars, F4 for
team filtering, and F5 for targeting debug; the settings file will allow
rebinding. Keyboard handling stays in the focused viewer window.

## 3. Planned repository layout

```text
game-diagnostics/
  README.md
  ARCHITECTURE.md
  PROGRESS.md
  GameDiagnostics.sln
  include/
    gd_driver_protocol.h       # C-compatible driver IOCTL contract
    gd_telemetry_protocol.h    # C-compatible telemetry wire contract
  driver/
    GdDiag.vcxproj
    driver.c                   # DriverEntry/unload
    device.c                   # control device, SDDL, IOCTL dispatch
    gd_validate.c              # pure request checks, also unit-tested in user mode
  src/
    common/                    # protocol, device client, codec, simulation, projection, targeting
    sim/                       # deterministic entities and pipe publisher
    viewer/                    # IPC client, diagnostics, D2D drawing, controls
  tests/
    common_tests/              # projections, FOV, protocol, config, driver validation
    driver_smoke/              # VM-only IOCTL positive/negative/access tests
    telemetry_tests/           # headless SimHost/pipe integration tests
    telemetry_bench/           # Phase 8 codec, simulation, and pipe benchmarks
    integration/               # simulator-to-viewer and driver smoke scripts
  docs/
    windows-build.md
    vm-setup.md
    debugging.md
    protocol.md
  scripts/
    install-test-driver.ps1     # VM-only service install/start/stop/remove/cycle
    check-portable.sh           # portable scaffold smoke check
```

Phase 2 contains VS2022 projects targeting the 26100 SDK/WDK build family. Its
Windows build gate will record the exact installed QFE revisions. The non-PnP driver will be
installed as a test-signed kernel service in the VM; the installation script
and exact `sc.exe` commands will be verified against the built binary in Phase
3.

## 4. Driver contract and lifecycle

The driver uses documented KMDF callbacks and WDF APIs. `DriverEntry` creates
the WDF driver in non-PnP mode and registers `EvtDriverUnload`. Initialization
creates one control device, assigns a protected SDDL and name, creates a
sequential default IOCTL queue, then finishes control-device initialization.
Any failure unwinds acquired resources. KMDF owns request and device objects;
the unload callback releases only resources created outside KMDF, if any.

The C-compatible header will define a protocol version, fixed-width wire
fields, and two custom IOCTLs using `METHOD_BUFFERED` and `FILE_READ_ACCESS`:

- `QUERY_INFO`: output driver protocol version, build identifier, and
  capabilities bitmask. No input payload.
- `ECHO`: input a fixed-size header and 64-bit nonce; output the same nonce and
  a status field. It exercises length checking and request/response handling.

The dispatch callback checks request code, actual input/output lengths,
protocol version, and reserved fields before writing output. Every path
completes the request once with an NTSTATUS and exact byte count. Unknown
requests return `STATUS_INVALID_DEVICE_REQUEST`. There is no IOCTL for memory
access, process enumeration, input injection, or privileged configuration.

The service is manually installed, started, stopped, and removed in the test VM.
The final deployment instructions will be verified against the built driver
and the VM's driver-signing settings rather than assumed here.

## 5. Telemetry contract

The simulator is a single-instance pipe server. The viewer is a same-user pipe
client. Each message has magic, major/minor version, type, payload length,
sequence number, and simulation timestamp. A short duplex `HELLO`/`HELLO_ACK`
exchange negotiates the major version and maximum entity count. A major-version
mismatch closes the connection with a clear error; minor versions may add
optional fields only.

Snapshots carry viewport dimensions, camera pose, row-major 4x4 view and
projection matrices, and 0..256 entities. Each entity has a stable numeric ID,
bounded UTF-8 name, team, health/max health, world-space center, dimensions,
and velocity. All received lengths and float values are validated. Total
message size is capped at 64 KiB. A malformed message disconnects the peer
without affecting the renderer or simulator. Reconnection is supported.

The transport is one-way for state. Viewer settings and virtual targeting
remain local. The simulator does not accept commands that change entities or
camera through the telemetry pipe.

## 6. Coordinates, rendering, and targeting

World space is left-handed: +X right, +Y up, +Z forward. Matrices are row-major
and multiply row vectors on the left (`clip = world * view * projection`). The
camera uses a D3D-style depth range of 0..1. A point is visible only if `w` is
positive and its projected depth is within the clip range. For normalized
device coordinates `(x, y)`, pixel coordinates are `((x + 1) * width / 2,
(1 - y) * height / 2)`. Tests will cover the center, viewport edges, points
behind the camera, and near-plane intersections.

Viewer renders a scene grid and simple entity shapes, then annotation boxes,
health bars, names, distances, and a targeting debug layer. Boxes are computed
from an entity's 3D bounds; partially clipped bounds require edge clipping
before the 2D rectangle is formed. Team filters, colors, line width, labels,
and range limits are configurable. Rendering interpolates from the latest two
valid snapshots where possible, with a stale-data indicator when updates stop.

Target selection uses the camera-to-entity direction, dot product for angular
separation, and a configurable half-angle field of view. Ties use a stable
entity ID; the default score favors the smallest angular offset, then distance.
Smoothing is time based (`alpha = 1 - exp(-lambda * dt)`) and updates a virtual
reticle. Debug drawing shows the FOV circle/cone, candidate vectors, selected
target, angular error, and smoothed reticle path. No OS input is generated.

## 7. Reliability and test strategy

- Pure math, parsing, and selection code is tested without a driver or window.
- The simulator uses a fixed seed and fixed timestep for reproducible test runs.
- Protocol tests cover truncated frames, oversize counts, bad versions,
  non-finite floats, and disconnect/reconnect.
- Driver tests cover successful opens and IOCTLs, invalid sizes and codes,
  access denial for a standard user, stop/unload, and repeated load cycles.
- Stress runs measure frame time, dropped telemetry, CPU use, and handle count.
- Driver Verifier and WinDbg are used only in the isolated test VM; crashes and
  verifier findings block completion until their root causes are addressed.

No undocumented kernel interface or protection bypass is part of the
acceptance criteria.

## 8. Recorded-demo adapter, first milestone

`src/common/goldsrc_demo` reads the fixed GoldSrc demo header and track
directory from a seekable file stream. It accepts demo protocol 5 and the
`cstrike` game directory, validates all string terminators and directory/track
bounds, caps entries at 1024, and leaves its result unchanged on failure.
`Cs16DemoInspect` is a small CLI over that parser. Frame payloads stay opaque
at this stage.

The adapter is separate from the named-pipe codec, scene projection, and
targeting code. A later replay source can translate decoded demo frames to
`gd::telemetry::Snapshot` and reuse the existing viewer, annotations, and
virtual targeting calculations. That work requires a verified recording and
a documented mapping from GoldSrc coordinates and camera state to the
viewer's left-handed matrix convention. The driver does not participate.
