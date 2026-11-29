# Driver testing in the VM

`GdDiag.sys` is only loaded inside a disposable Windows 11 x64 VM with test
signing enabled. Never enable test signing or load the driver on the
development host: it lowers the host's driver-signing protection, and some
software on the host may refuse to run while test signing is on.

Set up the VM once with [vm-setup.md](vm-setup.md). For crashes and live
debugging see [debugging.md](debugging.md).

## Gate procedure

From an elevated PowerShell in the VM, at the copied repository root:

```powershell
.\scripts\install-test-driver.ps1 -Action Install -Configuration Debug
.\scripts\install-test-driver.ps1 -Action Start
.\build\Debug\DriverSmoke.exe
.\build\Debug\DriverSmoke.exe --cycles 1000
.\scripts\install-test-driver.ps1 -Action Stop
.\build\Debug\DriverSmoke.exe --expect-absent
.\scripts\install-test-driver.ps1 -Action Cycle -Count 25
```

Standard-user access denial: start the driver, then from a **non-elevated**
prompt for a non-admin account run:

```powershell
.\build\Debug\DriverSmoke.exe --expect-denied
```

Driver Verifier (standard settings plus I/O verification) for repeat runs:

```powershell
verifier /standard /driver GdDiag.sys
# reboot, then repeat the gate procedure
verifier /reset
```

Clean up with `-Action Remove`. Restore the VM checkpoint after Verifier runs.

## Phase 4: viewer diagnostics in the VM

With the driver running:

1. Start `build\Debug\Viewer.exe` **as administrator**. The panel shows a
   green dot, "Driver: connected", protocol 1.0, build 20261129,
   "QUERY_INFO, ECHO", and an echo round-trip time.
2. With the viewer still open, run `-Action Stop`. It must succeed (the viewer
   holds no handle between probes). Within a second the panel shows "Driver:
   not loaded"; after `-Action Start` it returns to connected. F8 probes at once.
3. Start `Viewer.exe` as a standard user (`runas /user:gdtest ...`). The panel
   shows an amber dot and "Driver: access denied".

## Phase 9: final stress run under both verifiers

Driver Verifier (standard flags) checks the driver from the kernel's side;
the KMDF verifier checks its use of the framework. Both on, then stress:

```powershell
.\scripts\install-test-driver.ps1 -Action WdfVerifierOn
verifier /standard /driver GdDiag.sys
# reboot, then in a new elevated PowerShell at C:\GdDiagLab:
.\scripts\install-test-driver.ps1 -Action Start
.\build\Debug\DriverSmoke.exe --stress 300 --threads 8    # 5 minutes
.\build\Debug\DriverSmoke.exe --cycles 1000
verifier /query                                           # GdDiag.sys listed, no faults
.\scripts\install-test-driver.ps1 -Action Stop
.\scripts\install-test-driver.ps1 -Action Cycle -Count 50
.\scripts\install-test-driver.ps1 -Action WdfVerifierOff
verifier /reset
# reboot
```

Optionally run `Viewer.exe` elevated during the stress run: it probes once a
second, adding a second client with its own open/close pattern.

## What DriverSmoke checks

- `QUERY_INFO` returns exactly 16 bytes, protocol version 1, and both
  capability bits; a larger output buffer still returns 16 bytes.
- `ECHO` round-trips three nonces, including 0 and all-ones, with status 0 and
  a zero reserved field, and works when input and output are the same buffer.
- Rejections: unknown code (`ERROR_INVALID_FUNCTION`), `QUERY_INFO` with input
  or short/no output, `ECHO` with short/no input, short output, wrong size field
  (`ERROR_INVALID_PARAMETER` / `ERROR_INSUFFICIENT_BUFFER`), and wrong major
  version (`ERROR_REVISION_MISMATCH`).
- A handle opened without read access gets `ERROR_ACCESS_DENIED` on IOCTLs.
- `--expect-absent`: the device is gone after unload (`ERROR_FILE_NOT_FOUND`).
- `--expect-denied`: a standard user cannot open it (`ERROR_ACCESS_DENIED`).
- Every mode also runs the Phase 4 `gd::probe_driver` client once per cycle
  and checks it reports connected, absent, or access denied accordingly.
  Expected totals: 34 checks for one cycle, 23011 for `--cycles 1000`, and 2
  for `--expect-absent` / `--expect-denied`.
- `--stress S --threads N`: N threads issue a random mix of eight request
  kinds (valid `QUERY_INFO`/`ECHO`, shared-buffer `ECHO`, wrong version,
  short input of every length, short output of every length, unknown code,
  input on `QUERY_INFO`) for S seconds, reopening their handle every 64
  requests. Every reply must match the contract; prints request rate, opens,
  open failures, and mismatches (all must be 0 except the first two), then 4
  checks.

Record the results, Verifier outcome, and any bug check analysis in
`PROGRESS.md`. Any crash or Verifier finding blocks the gate.
