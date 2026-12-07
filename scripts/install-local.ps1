param(
    [ValidateSet("System", "User")]
    [string]$Scope = "System",
    [string]$Config = "RelWithDebInfo"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$DllPath = Join-Path $RepoRoot "build_x64\rundir\$Config\moonlight-obs.dll"
$PdbPath = Join-Path $RepoRoot "build_x64\rundir\$Config\moonlight-obs.pdb"
$DataDir = Join-Path $RepoRoot "data"

if (-not (Test-Path $DllPath)) {
    throw "Built plugin not found at $DllPath. Run cmake --build --preset windows-x64 first."
}

$BaseDir = if ($Scope -eq "System") {
    Join-Path $env:ProgramData "obs-studio\plugins\moonlight-obs"
} else {
    Join-Path $env:APPDATA "obs-studio\plugins\moonlight-obs"
}

$BinDest = Join-Path $BaseDir "bin\64bit"
$DataDest = Join-Path $BaseDir "data"

New-Item -ItemType Directory -Force -Path $BinDest, $DataDest | Out-Null
Copy-Item $DllPath (Join-Path $BinDest "moonlight-obs.dll") -Force
if (Test-Path $PdbPath) {
    Copy-Item $PdbPath (Join-Path $BinDest "moonlight-obs.pdb") -Force
}
Copy-Item (Join-Path $DataDir "*") $DataDest -Recurse -Force

Write-Host "Installed moonlight-obs ($Config) to: $BaseDir" -ForegroundColor Green
Write-Host "Restart OBS Studio and open Tools -> Moonlight Settings to pair your gaming PC."
