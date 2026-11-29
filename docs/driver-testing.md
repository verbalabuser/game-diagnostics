# Driver testing in the VM (Phase 3 gate)

`GdDiag.sys` is only loaded inside a disposable Windows 11 x64 VM with test
signing enabled. Never enable test signing or load the driver on the
development host: it lowers the host's driver-signing protection, and some
software on the host may refuse to run while test signing is on.

## One-time VM setup

1. Create a Windows 11 x64 VM (Hyper-V, VMware, or VirtualBox) and take a
   clean checkpoint.
   Hyper-V reference VM used for this project: `GdDiag-TestVM`, Generation 2,
   4 vCPU, 8 GB static RAM, 64 GB VHDX, vTPM, Default Switch, Guest Service
   Interface enabled, checkpoint `01-fresh-install` taken right after setup.
2. With the VM off, disable Secure Boot (host, elevated:
   `Set-VMFirmware -VMName GdDiag-TestVM -EnableSecureBoot Off`). Test signing
   cannot be enabled while Secure Boot is on.
3. On the host, pack the build output, scripts, and the driver's public test
   certificate (taken from `GdDiag.sys`'s own signature):

   ```powershell
   .\scripts\new-vm-bundle.ps1
   ```

   Copy `build\vm-bundle.zip` into the VM (host, elevated, VM running):
   `Copy-VMFile -Name GdDiag-TestVM -SourcePath .\build\vm-bundle.zip -DestinationPath C:\GdDiagLab\vm-bundle.zip -FileSource Host -CreateFullPath -Force`.
   `DriverSmoke.exe` links the C runtime statically, so no Visual Studio
   runtime is needed in the VM.
4. In the VM, extract it to `C:\GdDiagLab` and, from an elevated PowerShell:

   ```powershell
   Set-ExecutionPolicy -Scope Process Bypass
   C:\GdDiagLab\scripts\setup-test-vm.ps1
   ```

   It trusts the test certificate (LocalMachine Root and Trusted Publishers)
   and runs `bcdedit /set testsigning on`. Reboot; the desktop shows a
   "Test Mode" watermark. Take a checkpoint (for example `02-test-mode`).
   Rebuilding changes the binaries but not the certificate, so later bundles
   only need to be copied and extracted again.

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

Record the results, Verifier outcome, and any bug check analysis in
`PROGRESS.md`. Any crash or Verifier finding blocks the gate.
