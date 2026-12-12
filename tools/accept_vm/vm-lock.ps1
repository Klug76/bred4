# Per-project acceptance lock: one run per project at a time, across repos.
# The lock lives next to the project's clones; different projects never
# share it. A crashed run's lock is reclaimed after its PID is gone or
# the TTL expires.
function Lock-VmAcceptance {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Owner,
        [int]$TtlMinutes = 120
    )
    New-Item -ItemType Directory -Path (Split-Path $Path -Parent) -Force |
        Out-Null
    for ($attempt = 0; $attempt -lt 2; $attempt++) {
        try {
            $fs = [IO.File]::Open($Path, [IO.FileMode]::CreateNew,
                                  [IO.FileAccess]::Write,
                                  [IO.FileShare]::None)
            try {
                $info = @{ pid = $PID; owner = $Owner
                           time = (Get-Date).ToString('o') } |
                    ConvertTo-Json
                $bytes = [Text.Encoding]::UTF8.GetBytes($info)
                $fs.Write($bytes, 0, $bytes.Length)
            } finally {
                $fs.Dispose()
            }
            return [pscustomobject]@{ Path = $Path; Owner = $Owner }
        } catch {
            $held = $null
            try {
                $held = (Get-Content $Path -Raw -ErrorAction Stop) |
                    ConvertFrom-Json
            } catch { }
            $stale = $true
            if ($held -and $held.pid -and $held.time) {
                $proc = Get-Process -Id ([int]$held.pid) `
                    -ErrorAction SilentlyContinue
                $age = ((Get-Date) - [datetime]$held.time).TotalMinutes
                if ($proc -and $age -lt $TtlMinutes) { $stale = $false }
            }
            if ($stale) {
                Remove-Item $Path -Force -ErrorAction SilentlyContinue
                continue
            }
            throw ("Another acceptance run is active for this project: " +
                   "pid=$($held.pid) owner='$($held.owner)' " +
                   "since=$($held.time). Lock: $Path")
        }
    }
    throw "Could not acquire the acceptance lock: $Path"
}

function Unlock-VmAcceptance {
    param($Lock)
    if ($Lock -and $Lock.Path) {
        Remove-Item $Lock.Path -Force -ErrorAction SilentlyContinue
    }
}
