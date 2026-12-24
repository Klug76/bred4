#Requires -Version 5.1
<#
Builds and signs the updater manifest from a local executable.

Used by the HTTPS acceptance stand (tools/accept_vm/update_stand): the manifest
format, the signature and the asset name match tools/sign_release.ps1, which
does the same for a published GitHub release. The exe keeps its own name in the
output directory so the stand can serve dist/<tag>/ directly.
#>
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$ExePath,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$KeyPath = (Join-Path $env:USERPROFILE '.bred4\update-signing-key.pfx'),
    [Security.SecureString]$Passphrase
)
$ErrorActionPreference = 'Stop'

if ($Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Version must be X.Y.Z: '$Version'"
}
$exe = (Resolve-Path -LiteralPath $ExePath).Path
if (-not (Test-Path -LiteralPath $KeyPath)) {
    throw "Signing key not found: $KeyPath"
}
$assetName = "bred4-$Version-windows-x64.exe"

$vi = [Diagnostics.FileVersionInfo]::GetVersionInfo($exe)
$parts = $Version.Split('.') | ForEach-Object { [int]$_ }
if ($vi.FileMajorPart -ne $parts[0] -or
    $vi.FileMinorPart -ne $parts[1] -or
    $vi.FileBuildPart -ne $parts[2]) {
    throw ("VERSIONINFO $($vi.FileMajorPart).$($vi.FileMinorPart).$($vi.FileBuildPart) " +
        "does not match $Version")
}

$sha = [Security.Cryptography.SHA256]::Create()
try {
    $hash = (($sha.ComputeHash([IO.File]::ReadAllBytes($exe))) |
        ForEach-Object { $_.ToString('x2') }) -join ''
} finally { $sha.Dispose() }
$size = (Get-Item -LiteralPath $exe).Length

$manifest = @(
    '{'
    '  "schema": 1,'
    '  "product": "bred4",'
    "  `"version`": `"$Version`","
    '  "arch": "x64",'
    "  `"asset`": `"$assetName`","
    "  `"size`": $size,"
    "  `"sha256`": `"$hash`""
    '}'
    ''
) -join "`n"
$manifestBytes = [Text.UTF8Encoding]::new($false).GetBytes($manifest)

if (-not $Passphrase) {
    $Passphrase = Read-Host -AsSecureString 'Passphrase for the signing key'
}
$cert = New-Object Security.Cryptography.X509Certificates.X509Certificate2(
    $KeyPath, $Passphrase)
$key = [Security.Cryptography.X509Certificates.ECDsaCertificateExtensions]::GetECDsaPrivateKey($cert)
if (-not $key) { throw 'Private key is not accessible' }

$sig = $null
try {
    $sig = $key.SignData($manifestBytes,
        [Security.Cryptography.HashAlgorithmName]::SHA256,
        [Security.Cryptography.DSASignatureFormat]::P1363)
} catch {
    $sig = $key.SignData($manifestBytes,
        [Security.Cryptography.HashAlgorithmName]::SHA256)
}
if ($sig.Length -ne 64) {
    throw "Signature is $($sig.Length) bytes, expected 64 (raw r||s)"
}
$ok = $false
try {
    $ok = $key.VerifyData($manifestBytes, $sig,
        [Security.Cryptography.HashAlgorithmName]::SHA256,
        [Security.Cryptography.DSASignatureFormat]::P1363)
} catch {
    $ok = $key.VerifyData($manifestBytes, $sig,
        [Security.Cryptography.HashAlgorithmName]::SHA256)
}
if (-not $ok) { throw 'Signature self-check failed' }

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
[IO.File]::WriteAllBytes((Join-Path $OutDir 'bred4-win64.manifest'),
                          $manifestBytes)
[IO.File]::WriteAllBytes((Join-Path $OutDir 'bred4-win64.manifest.sig'), $sig)
Copy-Item -LiteralPath $exe -Destination (Join-Path $OutDir $assetName) -Force

"asset=$assetName"
"size=$size"
"sha256=$hash"
"out=$OutDir"
