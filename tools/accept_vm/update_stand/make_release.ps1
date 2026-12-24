#Requires -Version 5.1
<#
Builds one update-stand release: signs the manifest for a local exe and writes
the GitHub-shaped releases.json next to dist/.

The exe must carry VERSIONINFO == -Version; build it with a temporary
`project(bred4 VERSION ...)` bump and restore the source afterwards.
#>
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$ExePath,
    [Parameter(Mandatory = $true)][string]$OutRoot,
    [string]$BaseUrl = 'https://localhost:8443',
    [string]$KeyPath = (Join-Path $env:USERPROFILE '.bred4\update-signing-key.pfx'),
    [Security.SecureString]$Passphrase
)
$ErrorActionPreference = 'Stop'

$tag = "v$Version"
$asset = "bred4-$Version-windows-x64.exe"
$dist = Join-Path $OutRoot "dist\$tag"
New-Item -ItemType Directory -Path $dist -Force | Out-Null

& (Join-Path $PSScriptRoot '..\..\sign_manifest.ps1') -Version $Version `
    -ExePath $ExePath -OutDir $dist -KeyPath $KeyPath -Passphrase $Passphrase

$url = "$BaseUrl/dist/$tag"
$json = @"
[
  {
    "tag_name": "$tag",
    "draft": false,
    "prerelease": true,
    "body": "<!-- bred4:update-notes -->\n- Stand build $Version\n- Served by the local HTTPS stand\n<!-- /bred4:update-notes -->",
    "assets": [
      { "name": "bred4-win64.manifest", "browser_download_url": "$url/bred4-win64.manifest" },
      { "name": "bred4-win64.manifest.sig", "browser_download_url": "$url/bred4-win64.manifest.sig" },
      { "name": "$asset", "browser_download_url": "$url/$asset" }
    ]
  }
]
"@
$jsonPath = Join-Path $OutRoot 'releases.json'
[IO.File]::WriteAllText($jsonPath, $json, [Text.UTF8Encoding]::new($false))

"root=$OutRoot"
"releases=$jsonPath"
"tag=$tag"
