#Requires -Version 5.1
<#
Serves a local updater release over HTTPS inside the guest.

ASCII-only on purpose (PowerShell 5.1 reads a BOM-less script as ANSI). Run it
elevated: importing the PFX into LocalMachine\My, trusting the certificate and
binding the port all need administrator rights.

Layout served from -Root:
  releases.json                                  GitHub-shaped release array
  dist/<tag>/bred4-win64.manifest
  dist/<tag>/bred4-win64.manifest.sig
  dist/<tag>/bred4-<version>-windows-x64.exe
#>
param(
    [string]$Root = 'C:\testshare\update_stand\root',
    [string]$Pfx = 'C:\testshare\update_stand\cert\stand.pfx',
    [string]$Cer = 'C:\testshare\update_stand\cert\stand.cer',
    [string]$PfxPassword = 'bred4stand',
    [int]$Port = 8443
)
$ErrorActionPreference = 'Stop'

$sec = ConvertTo-SecureString $PfxPassword -AsPlainText -Force
$cert = Import-PfxCertificate -FilePath $Pfx `
    -CertStoreLocation Cert:\LocalMachine\My -Password $sec
Import-Certificate -FilePath $Cer `
    -CertStoreLocation Cert:\LocalMachine\Root | Out-Null

$thumb = $cert.Thumbprint
& netsh http delete sslcert ipport=0.0.0.0:$Port | Out-Null
& netsh http add sslcert ipport=0.0.0.0:$Port certhash=$thumb `
    appid='{4dc3e181-e14b-4a21-b022-59fc669b0914}'
if ($LASTEXITCODE -ne 0) { throw "netsh add sslcert failed ($LASTEXITCODE)" }
& netsh http delete urlacl url="https://+:$Port/" | Out-Null
& netsh http add urlacl url="https://+:$Port/" user='Everyone'
if ($LASTEXITCODE -ne 0) { throw "netsh add urlacl failed ($LASTEXITCODE)" }

$listener = New-Object Net.HttpListener
$listener.Prefixes.Add("https://+:$Port/")
$listener.Start()
"stand: listening on https://localhost:$Port/ root=$Root"

try {
    while ($listener.IsListening) {
        $ctx = $listener.GetContext()
        $rel = $ctx.Request.Url.AbsolutePath.TrimStart('/')
        $file = Join-Path $Root ($rel -replace '/', '\')
        if ($rel -eq 'api/releases') { $file = Join-Path $Root 'releases.json' }
        if (Test-Path -LiteralPath $file -PathType Leaf) {
            $bytes = [IO.File]::ReadAllBytes($file)
            $ctx.Response.StatusCode = 200
            if ($file -like '*.json' -or $file -like '*.manifest') {
                $ctx.Response.ContentType = 'application/json'
            } else {
                $ctx.Response.ContentType = 'application/octet-stream'
            }
            $ctx.Response.ContentLength64 = $bytes.Length
            $ctx.Response.OutputStream.Write($bytes, 0, $bytes.Length)
            "stand: 200 $rel"
        } else {
            $ctx.Response.StatusCode = 404
            "stand: 404 $rel"
        }
        $ctx.Response.Close()
    }
} finally {
    $listener.Stop()
    $listener.Close()
}
