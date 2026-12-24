#Requires -Version 5.1
<#
One-time generation of the Bred4 update signing key.

Creates an ECDSA P-256 self-signed certificate, exports the private key to a
password-protected PFX outside the repository, and writes the 72-byte public
key blob (BCRYPT_ECCPUBLIC_BLOB) as a C header for the application.

The private key never enters the repository. Keep the PFX and its passphrase
offline and backed up: losing them stops the update channel for installed
copies (see docs/notes/app_update/bred4-update-plan.md, section 4.3).
#>
param(
    [string]$KeyPath = (Join-Path $env:USERPROFILE '.bred4\update-signing-key.pfx'),
    [Parameter(Mandatory = $true)][string]$HeaderOut,
    [string]$Subject = 'CN=Bred4 Update Signing',
    [switch]$Force
)
$ErrorActionPreference = 'Stop'

if ((Test-Path $KeyPath) -and -not $Force) {
    throw "Key already exists: $KeyPath (use -Force to replace it)"
}
$keyDir = Split-Path -Parent $KeyPath
New-Item -ItemType Directory -Path $keyDir -Force | Out-Null

$bstr = [IntPtr]::Zero
$cert = $null
try {
    $secure = Read-Host -AsSecureString 'Passphrase for the signing key'
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    $plain = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
    if ($plain.Length -lt 12) { throw 'Passphrase must be at least 12 characters' }

    $cert = New-SelfSignedCertificate -Subject $Subject -KeyAlgorithm ECDSA_P256 `
        -KeyExportPolicy Exportable -KeyUsage DigitalSignature `
        -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(20)

    $pfx = $cert.Export(
        [Security.Cryptography.X509Certificates.X509ContentType]::Pfx, $secure)
    [IO.File]::WriteAllBytes($KeyPath, $pfx)

    $ecdsa = [Security.Cryptography.X509Certificates.ECDsaCertificateExtensions]::GetECDsaPrivateKey($cert)
    if (-not $ecdsa) { throw 'Private key is not accessible' }
    $p = $ecdsa.ExportParameters($false)
    if ($p.Q.X.Length -ne 32 -or $p.Q.Y.Length -ne 32) {
        throw "Unexpected public key size: X=$($p.Q.X.Length) Y=$($p.Q.Y.Length)"
    }

    # BCRYPT_ECCPUBLIC_BLOB: magic, cbKey, X, Y (little-endian header).
    $blob = New-Object byte[] 72
    [BitConverter]::GetBytes([uint32]0x31534345).CopyTo($blob, 0)
    [BitConverter]::GetBytes([uint32]32).CopyTo($blob, 4)
    $p.Q.X.CopyTo($blob, 8)
    $p.Q.Y.CopyTo($blob, 40)

    $sha = [Security.Cryptography.SHA256]::Create()
    try { $fingerprint = (($sha.ComputeHash($blob)) | ForEach-Object { $_.ToString('x2') }) -join '' }
    finally { $sha.Dispose() }

    $lines = @()
    for ($i = 0; $i -lt 72; $i += 12) {
        $end = [Math]::Min($i + 11, 71)
        $chunk = $blob[$i..$end] | ForEach-Object { '0x{0:x2}' -f $_ }
        $lines += '    ' + ($chunk -join ', ')
    }
    $header = @(
        '/* Bred4 update signing public key: BCRYPT_ECCPUBLIC_BLOB for ECDSA P-256. */'
        '/* Public key SHA-256: ' + $fingerprint + ' */'
        '#pragma once'
        '#include <stdint.h>'
        ''
        'static const uint8_t k_update_pubkey[72] = {'
        ($lines -join ",`n")
        '};'
        ''
    ) -join "`n"
    Set-Content -Path $HeaderOut -Value $header -Encoding ASCII

    & icacls.exe $KeyPath /inheritance:r /grant:r "$($env:USERNAME):(F)" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "icacls failed with $LASTEXITCODE" }

    "key=$KeyPath"
    "header=$HeaderOut"
    "public_key_sha256=$fingerprint"
} finally {
    if ($bstr -ne [IntPtr]::Zero) {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
    }
    if ($cert) {
        Remove-Item ("Cert:\CurrentUser\My\" + $cert.Thumbprint) -Force -ErrorAction SilentlyContinue
    }
}
