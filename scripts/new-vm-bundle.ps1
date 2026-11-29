#Requires -Version 5.1
<#
.SYNOPSIS
    Host side: pack the build output, VM scripts, and the driver's public test
    certificate into build\vm-bundle.zip for copying into the test VM.

.DESCRIPTION
    The certificate is taken from GdDiag.sys's own signature, so it always
    matches the binary. Only the public certificate (.cer) is exported; the
    private key never leaves the build machine.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string[]]$Configuration = @('Debug', 'Release')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$Stage = Join-Path $RepoRoot 'build\vm-bundle'
$Zip = Join-Path $RepoRoot 'build\vm-bundle.zip'

if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
New-Item -ItemType Directory -Force (Join-Path $Stage 'scripts') | Out-Null

$thumbprints = @{}
foreach ($config in $Configuration) {
    $src = Join-Path $RepoRoot "build\$config"
    $dst = Join-Path $Stage "build\$config"
    New-Item -ItemType Directory -Force $dst | Out-Null
    foreach ($file in 'GdDiag.sys', 'GdDiag.pdb', 'DriverSmoke.exe', 'DriverSmoke.pdb', 'Viewer.exe', 'Viewer.pdb') {
        $path = Join-Path $src $file
        if (Test-Path $path) { Copy-Item $path $dst }
        elseif ($file -notlike '*.pdb') { throw "Missing $path. Build $config first." }
    }

    $signer = (Get-AuthenticodeSignature (Join-Path $src 'GdDiag.sys')).SignerCertificate
    if (-not $signer) { throw "build\$config\GdDiag.sys is not signed." }
    if (-not $thumbprints.ContainsKey($signer.Thumbprint)) {
        $cer = Join-Path $Stage "GdDiagTestCert-$($signer.Thumbprint.Substring(0, 8)).cer"
        [IO.File]::WriteAllBytes($cer, $signer.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
        $thumbprints[$signer.Thumbprint] = $signer.Subject
    }
}

Copy-Item (Join-Path $PSScriptRoot 'install-test-driver.ps1') (Join-Path $Stage 'scripts')
Copy-Item (Join-Path $PSScriptRoot 'setup-test-vm.ps1') (Join-Path $Stage 'scripts')
Copy-Item (Join-Path $RepoRoot 'docs\driver-testing.md') $Stage

if (Test-Path $Zip) { Remove-Item $Zip -Force }
Compress-Archive -Path (Join-Path $Stage '*') -DestinationPath $Zip

Write-Host "Bundle: $Zip"
$thumbprints.GetEnumerator() | ForEach-Object { Write-Host "Test certificate: $($_.Value) [$($_.Key)]" }
