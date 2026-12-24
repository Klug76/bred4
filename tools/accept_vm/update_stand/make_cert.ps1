#Requires -Version 5.1
<#
Creates the self-signed certificate for the local update stand.

The certificate is valid for "localhost" only and lives for a day: it is a
disposable lab artifact. Run once per stand setup on the host, then deploy the
PFX and CER into the guest.
#>
param(
    [string]$OutDir = (Join-Path $env:TEMP 'bred4-update-stand\cert'),
    [string]$Password = 'bred4stand'
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$cert = $null
try {
    $cert = New-SelfSignedCertificate -DnsName 'localhost' `
        -CertStoreLocation Cert:\CurrentUser\My `
        -KeyAlgorithm RSA -KeyLength 2048 -KeyExportPolicy Exportable `
        -KeyUsage DigitalSignature, KeyEncipherment `
        -NotAfter (Get-Date).AddDays(1)

    $pass = ConvertTo-SecureString $Password -AsPlainText -Force
    $pfxPath = Join-Path $OutDir 'stand.pfx'
    $cerPath = Join-Path $OutDir 'stand.cer'
    [IO.File]::WriteAllBytes($pfxPath, $cert.Export(
        [Security.Cryptography.X509Certificates.X509ContentType]::Pfx, $pass))
    [IO.File]::WriteAllBytes($cerPath, $cert.Export(
        [Security.Cryptography.X509Certificates.X509ContentType]::Cert))

    "pfx=$pfxPath"
    "cer=$cerPath"
    "password=$Password"
    "thumbprint=$($cert.Thumbprint)"
} finally {
    if ($cert) {
        Remove-Item ('Cert:\CurrentUser\My\' + $cert.Thumbprint) -Force `
            -ErrorAction SilentlyContinue
    }
}
