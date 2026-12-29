#Requires -Version 5.1
<#
Sign a published Bred4 Windows release for the in-app updater.

Steps: download the release asset, verify it against the GitHub build
attestation (repository, signer workflow, tagged commit, tag ref), check
VERSIONINFO, write the deterministic manifest, sign it with ECDSA P-256
(raw r||s, 64 bytes) and upload `bred4-win64.manifest` plus
`bred4-win64.manifest.sig`.

The signing key is a password-protected PFX outside the repository; create it
with tools/update_keygen.ps1. Existing release assets are never replaced: run
this script once per release, right after the release workflow finishes.
#>
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Repo = 'Klug76/bred4',
    [string]$RepoRoot = '',
    [string]$KeyPath = (Join-Path $env:USERPROFILE '.bred4\update-signing-key.pfx'),
    [string]$WorkDir = (Join-Path $env:TEMP 'bred4-sign'),
    [string]$SignerWorkflow = '.github/workflows/release.yml'
)
$ErrorActionPreference = 'Stop'

if (-not $RepoRoot) { $RepoRoot = Split-Path -Parent $PSScriptRoot }
if ($Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Version must be X.Y.Z: '$Version'"
}
$assetName = "bred4-$Version-windows-x64.exe"
$tag = "v$Version"

$tagCommit = (& git -C $RepoRoot rev-parse --verify "$tag^{commit}" 2>$null)
if ($LASTEXITCODE -ne 0 -or -not $tagCommit) {
    throw "Tag $tag not found in $RepoRoot"
}
$tagCommit = $tagCommit.Trim()
$head = (& git -C $RepoRoot rev-parse HEAD).Trim()
if ($head -ne $tagCommit) {
    Write-Warning "HEAD ($head) differs from $tag ($tagCommit); signing the published asset of the tag"
}

New-Item -ItemType Directory -Path $WorkDir -Force | Out-Null
$exePath = Join-Path $WorkDir $assetName

& gh release download $tag --repo $Repo --pattern $assetName --dir $WorkDir --clobber
if ($LASTEXITCODE -ne 0) { throw "gh release download failed ($LASTEXITCODE)" }
if (-not (Test-Path $exePath)) { throw "Asset not downloaded: $exePath" }

& gh attestation verify $exePath --repo $Repo `
    --signer-workflow "$Repo/$SignerWorkflow" `
    --source-digest $tagCommit `
    --source-ref "refs/tags/$tag" `
    --deny-self-hosted-runners
if ($LASTEXITCODE -ne 0) {
    throw ("Attestation verification failed ($LASTEXITCODE). The asset is not linked to " +
        "$Repo/$SignerWorkflow at commit $tagCommit; re-cut the release after " +
        "attestation is enabled in release.yml.")
}

$vi = [Diagnostics.FileVersionInfo]::GetVersionInfo($exePath)
$parts = $Version.Split('.') | ForEach-Object { [int]$_ }
if ($vi.FileMajorPart -ne $parts[0] -or
    $vi.FileMinorPart -ne $parts[1] -or
    $vi.FileBuildPart -ne $parts[2]) {
    throw ("VERSIONINFO $($vi.FileMajorPart).$($vi.FileMinorPart).$($vi.FileBuildPart) " +
        "does not match $Version")
}

$sha = [Security.Cryptography.SHA256]::Create()
try {
    $exeBytes = [IO.File]::ReadAllBytes($exePath)
    $exeHash = (($sha.ComputeHash($exeBytes)) | ForEach-Object { $_.ToString('x2') }) -join ''
} finally { $sha.Dispose() }
$exeSize = (Get-Item $exePath).Length

$manifest = @(
    '{'
    '  "schema": 1,'
    '  "product": "bred4",'
    "  `"version`": `"$Version`","
    '  "arch": "x64",'
    "  `"asset`": `"$assetName`","
    "  `"size`": $exeSize,"
    "  `"sha256`": `"$exeHash`""
    '}'
    ''
) -join "`n"
$manifestBytes = [Text.UTF8Encoding]::new($false).GetBytes($manifest)

$bstr = [IntPtr]::Zero
try {
    if (-not (Test-Path $KeyPath)) {
        throw "Signing key not found: $KeyPath (run tools/update_keygen.ps1)"
    }
    $secure = Read-Host -AsSecureString 'Passphrase for the signing key'
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    $cert = New-Object Security.Cryptography.X509Certificates.X509Certificate2($KeyPath, $secure)
    $ecdsa = [Security.Cryptography.X509Certificates.ECDsaCertificateExtensions]::GetECDsaPrivateKey($cert)
    if (-not $ecdsa) { throw 'Private key is not accessible' }

    $sig = $null
    try {
        $sig = $ecdsa.SignData($manifestBytes,
            [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.DSASignatureFormat]::P1363)
    } catch {
        $sig = $ecdsa.SignData($manifestBytes,
            [Security.Cryptography.HashAlgorithmName]::SHA256)
    }
    if ($sig.Length -ne 64) {
        throw "Signature is $($sig.Length) bytes, expected 64 (raw r||s)"
    }
    $ok = $false
    try {
        $ok = $ecdsa.VerifyData($manifestBytes, $sig,
            [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.DSASignatureFormat]::P1363)
    } catch {
        $ok = $ecdsa.VerifyData($manifestBytes, $sig,
            [Security.Cryptography.HashAlgorithmName]::SHA256)
    }
    if (-not $ok) { throw 'Signature self-check failed' }
} finally {
    if ($bstr -ne [IntPtr]::Zero) {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
    }
}

$manifestPath = Join-Path $WorkDir 'bred4-win64.manifest'
$sigPath = Join-Path $WorkDir 'bred4-win64.manifest.sig'
[IO.File]::WriteAllBytes($manifestPath, $manifestBytes)
[IO.File]::WriteAllBytes($sigPath, $sig)

& gh release upload $tag $manifestPath $sigPath --repo $Repo
if ($LASTEXITCODE -ne 0) {
    throw ("gh release upload failed ($LASTEXITCODE); assets may already exist " +
        "- release assets are never replaced")
}

"asset=$assetName"
"size=$exeSize"
"sha256=$exeHash"
"manifest=$manifestPath"
"signature=$sigPath"
"uploaded=$tag"
