# Debugging GdDiag with WinDbg

Two ways to debug the driver in the test VM: analyze a crash dump after a
bug check, or attach a live kernel debugger from the host over the network
(KDNET). Both use the PDBs that `new-vm-bundle.ps1` copies next to the
binaries (`C:\GdDiagLab\build\Debug\GdDiag.pdb`).

> Status: the commands below follow Microsoft's documented procedure and the
> project's file layout. They have not yet been exercised end to end on the
> reference VM (no bug check has occurred in any gate run); see
> `PROGRESS.md`, known limitations.

## Install WinDbg

On whichever machine runs the debugger (the VM for dumps, the host for live
debugging):

```powershell
winget install --id Microsoft.WinDbg --exact --source winget
```

## A. Crash dump analysis (inside the VM)

1. Make sure a kernel dump is written (default on Windows 11): System
   Properties > Advanced > Startup and Recovery > "Automatic memory dump",
   file `%SystemRoot%\MEMORY.DMP`. Keep at least the VM's RAM size (8 GB)
   free on C:.
2. After a bug check, let the VM reboot, then **before restoring any
   checkpoint**, open WinDbg as administrator: File > Open dump file >
   `C:\Windows\MEMORY.DMP`.
3. Symbols:

   ```
   .symfix c:\symbols
   .sympath+ C:\GdDiagLab\build\Debug
   .reload /f
   !analyze -v
   ```

4. Useful follow-ups:

   ```
   lm m GdDiag                    ; module loaded, symbols matched
   kb                             ; stack of the faulting thread
   !verifier 3 GdDiag.sys         ; Driver Verifier state (if it was on)
   !wdfkd.wdfldr                  ; KMDF version bound to GdDiag
   !wdfkd.wdfdriverinfo GdDiag 0x1f
   !wdfkd.wdflogdump GdDiag       ; KMDF in-flight recorder (IFR) log
   ```

   `!wdflogdump` needs the KMDF trace format: if it reports missing TMF
   data, run `!wdfkd.wdftmffile <WDK>\tools\tracing\x64\wdf01000.tmf` first.

To keep a dump, copy it somewhere the host can read before restoring a
checkpoint (for example a shared folder via an Enhanced Session drive
redirection; `Copy-VMFile` only copies host-to-guest).

## B. Live kernel debugging over the network (host <-> VM)

1. On the host, find its address on the Hyper-V Default Switch:

   ```powershell
   (Get-NetIPAddress -InterfaceAlias 'vEthernet (Default Switch)' -AddressFamily IPv4).IPAddress
   ```

2. In the VM (Terminal (Admin)), replace `<host-ip>` and choose a key of
   four dot-separated alphanumeric words:

   ```powershell
   bcdedit /dbgsettings net hostip:<host-ip> port:50000 key:gd.diag.lab.key
   bcdedit /debug on
   ```

   Reboot the VM. (`/debug on` and test signing both require Secure Boot off,
   which it already is.) Note: the Default Switch's address can change after
   a host reboot; re-run step 1 and `/dbgsettings` if the debugger stops
   connecting.
3. On the host, start WinDbg: File > Attach to kernel > Net, port 50000, the
   same key. Allow WinDbg through Windows Firewall when asked (private
   network). The debugger connects while the VM boots.
4. Symbols on the host point at the host build folder:

   ```
   .symfix c:\symbols
   .sympath+ C:\Users\<you>\Desktop\game-diagnostics\build\Debug
   .reload
   ```

5. Break on the driver once it loads, then on the dispatch routine:

   ```
   sxe ld:GdDiag.sys              ; stop when the module loads (sc start)
   g
   bp GdDiag!GdEvtIoDeviceControl
   bp GdDiag!GdCreateControlDevice
   g
   ```

   Run `DriverSmoke.exe` in the VM to hit the breakpoint; `dv` shows the
   lengths and control code, `!wdfkd.wdfrequest <request>` the request.
6. Turn it off afterwards: `bcdedit /debug off` in the VM, reboot.

## When a gate run fails

- Record the stop code, `!analyze -v` summary, and the faulting stack in
  `PROGRESS.md` before changing code (`docs/driver-testing.md`: any crash or
  Verifier finding blocks the gate).
- Fix, rebuild, refresh the bundle, restore `02-test-mode`, and repeat the
  whole gate, not only the failing step.
