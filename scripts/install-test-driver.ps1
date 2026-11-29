#Requires -Version 5.1
<#
.SYNOPSIS
    Install, start, stop, remove, or load-cycle the GdDiag test driver.

.DESCRIPTION
    VM-only. Refuses to run unless the session is elevated, the machine reports
    itself as a virtual machine, and test signing is enabled in the current boot
    entry. It never changes boot configuration or signing settings itself; see
    docs/driver-testing.md for the one-time VM setup.

.EXAMPLE
    .\scripts\install-test-driver.ps1 -Action Install -Configuration Debug
    .\scripts\install-test-driver.ps1 -Action Cycle -Count 25
    .\scripts\install-test-driver.ps1 -Action Remove
    .\scripts\install-test-driver.ps1 -Action WdfVerifierOn
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Install', 'Start', 'Stop', 'Remove', 'Status', 'Cycle', 'WdfVerifierOn', 'WdfVerifierOff')]
    [string]$Action,

    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',

    [ValidateRange(1, 1000)]
    [int]$Count = 10
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$ServiceName = 'GdDiag'
$RepoRoot = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RepoRoot "build\$Configuration"
$DriverPath = Join-Path $BuildDir 'GdDiag.sys'
$SmokePath = Join-Path $BuildDir 'DriverSmoke.exe'

function Assert-TestVm {
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run this script from an elevated PowerShell inside the test VM.'
    }

    $system = Get-CimInstance Win32_ComputerSystem
    $identity = "$($system.Manufacturer) $($system.Model)"
    if ($identity -notmatch 'Virtual|VMware|VirtualBox|QEMU|KVM|Xen|Parallels') {
        throw "This machine ('$identity') does not report itself as a VM. GdDiag is only installed in the disposable test VM."
    }

    $boot = (& bcdedit.exe /enum '{current}') -join "`n"
    if ($boot -notmatch '(?im)^\s*testsigning\s+Yes\s*$') {
        throw 'Test signing is not enabled for the current boot entry. Follow docs/driver-testing.md in the VM, then reboot.'
    }
}

function Get-GdService {
    Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
}

function Invoke-Sc {
    param([string[]]$Arguments)
    $output = & sc.exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "sc.exe $($Arguments -join ' ') failed with $LASTEXITCODE`n$($output -join "`n")"
    }
}

function Install-GdDriver {
    if (-not (Test-Path $DriverPath)) { throw "Driver not found: $DriverPath. Build the solution first." }
    if (Get-GdService) { throw "Service '$ServiceName' already exists. Run -Action Remove first." }
    Invoke-Sc @('create', $ServiceName, 'type=', 'kernel', 'start=', 'demand', 'error=', 'normal',
                'binPath=', $DriverPath, 'DisplayName=', 'Game Diagnostics Lab test driver')
    Write-Host "Installed $ServiceName -> $DriverPath (demand start)."
}

function Start-GdDriver {
    if ((Get-GdService).Status -ne 'Running') { Invoke-Sc @('start', $ServiceName) }
    Write-Host "$ServiceName running."
}

function Stop-GdDriver {
    $service = Get-GdService
    if ($service -and $service.Status -ne 'Stopped') {
        Invoke-Sc @('stop', $ServiceName)
        $service.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(10))
    }
    Write-Host "$ServiceName stopped."
}

function Remove-GdDriver {
    if (Get-GdService) {
        Stop-GdDriver
        Invoke-Sc @('delete', $ServiceName)
    }
    Write-Host "$ServiceName removed."
}

# KMDF's own verifier (separate from Driver Verifier): checks framework usage
# such as request completion, object lifetime, and IRQL rules. Read when the
# driver loads, so stop/start the driver after changing it.
function Set-WdfVerifier {
    param([bool]$Enabled)
    if (-not (Get-GdService)) { throw "Service '$ServiceName' is not installed." }
    $key = "HKLM:\SYSTEM\CurrentControlSet\Services\$ServiceName\Parameters\Wdf"
    if ($Enabled) {
        New-Item -Path $key -Force | Out-Null
        foreach ($name in 'VerifierOn', 'VerifyOn', 'VerboseOn') {
            New-ItemProperty -Path $key -Name $name -PropertyType DWord -Value 1 -Force | Out-Null
        }
        Write-Host "KMDF verifier enabled for $ServiceName (takes effect at the next driver start)."
    } else {
        if (Test-Path $key) { Remove-Item -Path $key -Recurse -Force }
        Write-Host "KMDF verifier disabled for $ServiceName (takes effect at the next driver start)."
    }
}

function Invoke-Smoke {
    param([string[]]$Arguments = @())
    if (-not (Test-Path $SmokePath)) { throw "DriverSmoke not found: $SmokePath" }
    & $SmokePath @Arguments
    if ($LASTEXITCODE -ne 0) { throw "DriverSmoke $($Arguments -join ' ') failed with $LASTEXITCODE" }
}

Assert-TestVm

switch ($Action) {
    'Install' { Install-GdDriver }
    'Start'   { Start-GdDriver }
    'Stop'    { Stop-GdDriver }
    'Remove'  { Remove-GdDriver }
    'Status'  { & sc.exe query $ServiceName }
    'WdfVerifierOn'  { Set-WdfVerifier $true }
    'WdfVerifierOff' { Set-WdfVerifier $false }
    'Cycle' {
        if (-not (Get-GdService)) { Install-GdDriver }
        for ($i = 1; $i -le $Count; $i++) {
            Write-Host "--- load cycle $i of $Count"
            Start-GdDriver
            Invoke-Smoke
            Stop-GdDriver
            Invoke-Smoke @('--expect-absent')
        }
        Write-Host "All $Count load/unload cycles passed."
    }
}
