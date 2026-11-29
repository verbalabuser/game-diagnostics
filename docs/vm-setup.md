# Test VM setup (reproducible)

The kernel driver is only ever loaded in this disposable VM. The host keeps
Secure Boot and normal driver-signing enforcement. Everything here was done
for the reference VM recorded in `PROGRESS.md` (Hyper-V on Windows 11 26H2).

## 1. Host prerequisites

- Windows 11 Pro/Enterprise with virtualization enabled in firmware.
- Hyper-V (elevated, then reboot):

  ```powershell
  Enable-WindowsOptionalFeature -Online -FeatureName Microsoft-Hyper-V -All -NoRestart
  ```

- A Windows 11 x64 ISO from microsoft.com/software-download/windows11.
- The project built in Debug and/or Release (`docs/windows-build.md`).

## 2. Create the VM (host, elevated PowerShell)

```powershell
$name = 'GdDiag-TestVM'
$iso  = "$env:USERPROFILE\Downloads\<Windows 11 ISO>.iso"
$vhd  = Join-Path (Get-VMHost).VirtualHardDiskPath "$name.vhdx"
New-VM -Name $name -Generation 2 -MemoryStartupBytes 8GB -NewVHDPath $vhd -NewVHDSizeBytes 64GB -SwitchName 'Default Switch'
Set-VM -Name $name -ProcessorCount 4 -StaticMemory -AutomaticCheckpointsEnabled $false -CheckpointType Standard
Set-VMKeyProtector -VMName $name -NewLocalKeyProtector
Enable-VMTPM -VMName $name
Enable-VMIntegrationService -VMName $name -Name 'Guest Service Interface'
$dvd = Add-VMDvdDrive -VMName $name -Path $iso -Passthru
Set-VMFirmware -VMName $name -EnableSecureBoot On -SecureBootTemplate 'MicrosoftWindows' -FirstBootDevice $dvd
```

Connect in Hyper-V Manager, start, press a key at "Press any key to boot from
CD or DVD", and install Windows 11 Pro ("I don't have a product key"). Recent
builds have no "Domain join instead"; either try Shift+F10 then
`start ms-cxh:localonly`, or sign in with a Microsoft account and switch to a
local account afterwards (Settings > Accounts > Your info). Shut down.

## 3. Prepare for test-signed drivers (host, elevated, VM off)

```powershell
Checkpoint-VM -Name GdDiag-TestVM -SnapshotName '01-fresh-install'
Get-VMDvdDrive -VMName GdDiag-TestVM | Set-VMDvdDrive -Path $null
Set-VMFirmware -VMName GdDiag-TestVM -EnableSecureBoot Off -FirstBootDevice (Get-VMHardDiskDrive -VMName GdDiag-TestVM)
```

Test signing cannot be enabled while Secure Boot is on; Secure Boot stays on
on the host.

## 4. Copy the bundle (host)

```powershell
.\scripts\new-vm-bundle.ps1     # build\vm-bundle.zip: binaries, PDBs, scripts, public test cert
# elevated, VM running:
Copy-VMFile -Name GdDiag-TestVM -SourcePath .\build\vm-bundle.zip -DestinationPath C:\GdDiagLab\vm-bundle.zip -FileSource Host -CreateFullPath -Force
```

The certificate is exported from `GdDiag.sys`'s own signature (public part
only). All user-mode programs link the C runtime statically.

## 5. One-time guest setup (VM, Terminal (Admin))

```powershell
Expand-Archive -Path C:\GdDiagLab\vm-bundle.zip -DestinationPath C:\GdDiagLab -Force
Set-ExecutionPolicy -Scope Process Bypass
C:\GdDiagLab\scripts\setup-test-vm.ps1
```

The script refuses to run unless elevated, in a VM, and with Secure Boot
off. It trusts the certificate in LocalMachine Root and TrustedPublisher with
`certutil` (`Import-Certificate` returns E_ACCESSDENIED on build 26300) and
runs `bcdedit /set testsigning on`. Reboot; the desktop shows "Test Mode".
Then on the host: `Checkpoint-VM -Name GdDiag-TestVM -SnapshotName '02-test-mode'`.

Later rebuilds keep the same certificate, so only step 4 and the
`Expand-Archive` line are needed again.

## Pitfalls seen while building this VM

- "Extract All" in Explorer suggests a `vm-bundle` subfolder; use the
  `Expand-Archive` line above so paths match the docs.
- `Set-ExecutionPolicy -Scope Process` applies to the current window only.
- "Terminal" is not "Terminal (Admin)": check with
  `([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole('Administrators')`.
- `runas` error 1326 means a wrong password; reset with `net user gdtest *`.
- Changing display scaling on the host may sign you out; anything running
  (SimHost, viewer) stops.
