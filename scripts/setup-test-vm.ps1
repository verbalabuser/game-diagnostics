#Requires -Version 5.1
<#
.SYNOPSIS
    Guest side, run once inside the test VM: trust the GdDiag test certificate
    and enable test signing.

.DESCRIPTION
    Refuses to run unless elevated, inside a VM, and with Secure Boot off.
    Imports every GdDiagTestCert-*.cer next to the bundle root into the local
    machine's Trusted Root and Trusted Publishers stores, then runs
    `bcdedit /set testsigning on`. Reboot afterwards.
#>
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$BundleRoot = Split-Path -Parent $PSScriptRoot

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run from an elevated PowerShell inside the test VM.'
}

$system = Get-CimInstance Win32_ComputerSystem
$identity = "$($system.Manufacturer) $($system.Model)"
if ($identity -notmatch 'Virtual|VMware|VirtualBox|QEMU|KVM|Xen|Parallels') {
    throw "This machine ('$identity') does not report itself as a VM. Run this only in the test VM."
}

$secureBoot = $false
try { $secureBoot = Confirm-SecureBootUEFI } catch { $secureBoot = $false }
if ($secureBoot) {
    throw 'Secure Boot is on. Turn it off in the VM settings (host: Set-VMFirmware -EnableSecureBoot Off) and retry.'
}

$certs = @(Get-ChildItem $BundleRoot -Filter 'GdDiagTestCert-*.cer')
if ($certs.Count -eq 0) { throw "No GdDiagTestCert-*.cer found in $BundleRoot." }
foreach ($cer in $certs) {
    foreach ($store in 'Root', 'TrustedPublisher') {
        # certutil rather than Import-Certificate: on recent Windows 11 builds the
        # cmdlet can fail with E_ACCESSDENIED on LocalMachine\Root even when elevated.
        $output = & certutil.exe -f -addstore $store $cer.FullName
        if ($LASTEXITCODE -ne 0) {
            throw "certutil -addstore $store failed with $LASTEXITCODE`n$($output -join "`n")"
        }
    }
    Write-Host "Trusted $($cer.Name) in LocalMachine\Root and LocalMachine\TrustedPublisher."
}

& bcdedit.exe /set testsigning on
if ($LASTEXITCODE -ne 0) { throw "bcdedit failed with $LASTEXITCODE." }

Write-Host ''
Write-Host 'Test signing enabled. Reboot the VM, then follow docs\driver-testing.md "Gate procedure".'
