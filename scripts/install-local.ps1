param(
    [ValidateSet("RelWithDebInfo", "Release", "Debug")]
    [string]$Config = "RelWithDebInfo",
    [ValidateSet("System", "User")]
    [string]$Scope = "System"
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$buildBin = Join-Path $repoRoot "build_x64\$Config"
$dllPath = Join-Path $buildBin "moonlight-obs.dll"
$ff7Path = Join-Path $buildBin "moonlight-dec-ff7.dll"
$ff8Path = Join-Path $buildBin "moonlight-dec-ff8.dll"
$localeSrc = Join-Path $repoRoot "data\locale\en-US.ini"

foreach ($f in @($dllPath, $ff7Path, $ff8Path)) {
    if (-not (Test-Path -LiteralPath $f)) {
        throw "Required plugin binary not found: $f. Run 'cmake --build --preset windows-x64 --config $Config' first."
    }
}

$pluginRoot = if ($Scope -eq "System") {
    Join-Path $env:ProgramData "obs-studio\plugins\moonlight-obs"
} else {
    Join-Path $env:APPDATA "obs-studio\plugins\moonlight-obs"
}

$binDir = Join-Path $pluginRoot "bin\64bit"
$localeDir = Join-Path $pluginRoot "data\locale"

New-Item -ItemType Directory -Path $binDir, $localeDir -Force | Out-Null
Copy-Item -LiteralPath $dllPath -Destination (Join-Path $binDir "moonlight-obs.dll") -Force
Copy-Item -LiteralPath $ff7Path -Destination (Join-Path $binDir "moonlight-dec-ff7.dll") -Force
Copy-Item -LiteralPath $ff8Path -Destination (Join-Path $binDir "moonlight-dec-ff8.dll") -Force
Copy-Item -LiteralPath $localeSrc -Destination (Join-Path $localeDir "en-US.ini") -Force

Write-Host "Installed universal moonlight-obs ($Config, OBS 31.1/32/33) to: $pluginRoot" -ForegroundColor Green
Write-Host "Restart OBS Studio and open Tools -> Moonlight Settings to pair your gaming PC."
