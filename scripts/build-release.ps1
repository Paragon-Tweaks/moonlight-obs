[CmdletBinding()]
param(
    [string]$Version,
    [string]$GithubRepo = "Paragon-Tweaks/moonlight-obs",
    [string]$CertSha1,
    [string]$CertSubject,
    [string]$TimestampUrl = "http://timestamp.sectigo.com",
    [switch]$NoPublish,
    [switch]$Draft,
    [switch]$AllowDirty,
    [switch]$SkipTests,
    [switch]$Unsigned
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$RepoRoot = Split-Path -Parent $PSScriptRoot
$SemverRegex = '^\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$'
$FallbackTimestampUrl = "http://timestamp.digicert.com"

function Get-BuildspecVersion {
    param([string]$BuildspecPath)
    $spec = Get-Content -Path $BuildspecPath -Raw | ConvertFrom-Json
    if (-not $spec.version) {
        throw "Could not determine 'version' from $BuildspecPath"
    }
    return [string]$spec.version
}

function Resolve-GithubRepoSlug {
    param([string]$RepoParam)
    $repoSlug = $RepoParam.Trim().Trim('/')
    if ($repoSlug -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') {
        throw "Invalid -GithubRepo '$RepoParam'. Expected '<owner>/<repo>' (e.g., 'Paragon-Tweaks/moonlight-obs')."
    }
    return $repoSlug
}

function Find-CMake {
    $cmd = Get-Command "cmake.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $candidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\CMake\bin\cmake.exe"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath $c)) { return $c }
    }
    throw "cmake.exe not found. Install CMake or Visual Studio 2022 C++ Build Tools."
}

function Find-SignTool {
    $cmd = Get-Command "signtool.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $kitRoots = @(
        "${env:ProgramFiles(x86)}\Windows Kits\10\bin",
        "$env:ProgramFiles\Windows Kits\10\bin"
    )
    $candidates = @()
    foreach ($kitRoot in $kitRoots) {
        if (-not $kitRoot -or -not (Test-Path -LiteralPath $kitRoot)) { continue }
        $found = @(Get-ChildItem -Path (Join-Path $kitRoot "*\x64\signtool.exe") -File -ErrorAction SilentlyContinue)
        foreach ($item in $found) {
            $verFolder = Split-Path -Leaf (Split-Path -Parent $item.DirectoryName)
            $parsedVer = [version]"0.0.0.0"
            [void][version]::TryParse($verFolder, [ref]$parsedVer)
            $candidates += [pscustomobject]@{ Path = $item.FullName; Version = $parsedVer }
        }
    }
    if ($candidates.Count -gt 0) {
        return ($candidates | Sort-Object -Property Version -Descending | Select-Object -First 1).Path
    }
    return $null
}

function Find-Iscc {
    $cmd = Get-Command "iscc.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $candidates = @(
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath $c)) { return $c }
    }
    return $null
}

function Invoke-NativeProbe {
    param(
        [string]$Executable,
        [string[]]$Arguments
    )
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & $Executable @Arguments 2>&1
        $exitCode = $LASTEXITCODE
        return [pscustomobject]@{
            ExitCode = $exitCode
            Output   = ($output | Out-String).Trim()
        }
    } finally {
        $ErrorActionPreference = $prevEap
    }
}

function Invoke-SignAndVerify {
    param(
        [string]$SignToolPath,
        [string]$FilePath,
        [string]$Description,
        [string]$Sha1Thumbprint,
        [string]$SubjectName,
        [string]$PrimaryTimestampUrl,
        [string]$BackupTimestampUrl
    )

    $baseArgs = @("sign", "/fd", "SHA256", "/td", "SHA256", "/d", $Description, "/du", "https://paragontweaks.net")
    if ($Sha1Thumbprint) {
        $baseArgs += @("/sha1", $Sha1Thumbprint)
    } elseif ($SubjectName) {
        $baseArgs += @("/n", $SubjectName)
    } else {
        $baseArgs += "/a"
    }

    $signed = $false
    foreach ($tsUrl in @($PrimaryTimestampUrl, $BackupTimestampUrl)) {
        if (-not $tsUrl) { continue }
        Write-Host "Signing $(Split-Path -Leaf $FilePath) (timestamp: $tsUrl)..."
        $signArgs = @($baseArgs + @("/tr", $tsUrl, $FilePath))
        & $SignToolPath @signArgs
        if ($LASTEXITCODE -eq 0) {
            $signed = $true
            break
        }
        Write-Warning "signtool failed with timestamp server $tsUrl (exit code $LASTEXITCODE); retrying..."
    }
    if (-not $signed) {
        throw "Failed to Authenticode-sign $FilePath"
    }

    Write-Host "Verifying signature on $(Split-Path -Leaf $FilePath)..."
    & $SignToolPath verify /pa /v $FilePath | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Authenticode signature verification failed for $FilePath"
    }
}

Push-Location $RepoRoot
$DistDir = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "stage"

try {
    $buildspecPath = Join-Path $RepoRoot "buildspec.json"
    $specVersion = Get-BuildspecVersion -BuildspecPath $buildspecPath
    if (-not $Version) {
        $Version = $specVersion
    }
    if ($Version -notmatch $SemverRegex) {
        throw "Invalid -Version '$Version'. Expected semver like '0.1.0'."
    }
    if ($Version -ne $specVersion) {
        throw "Version '$Version' does not match buildspec.json version '$specVersion'. Update buildspec.json first."
    }

    $repoSlug = Resolve-GithubRepoSlug -RepoParam $GithubRepo
    $TagName = "v$Version"

    # 1. Working tree check (unless -AllowDirty or -NoPublish)
    if (-not $AllowDirty -and -not $NoPublish) {
        $status = (& git status --porcelain) | Out-String
        if ($status.Trim().Length -gt 0) {
            throw "Working tree has uncommitted changes. Commit or pass -AllowDirty."
        }
    }

    # 2. Locate required tools
    $CMakePath = Find-CMake
    $IsccPath = Find-Iscc
    if (-not $IsccPath) {
        throw "Inno Setup 6 (ISCC.exe) not found. Install via: winget install JRSoftware.InnoSetup"
    }

    $SignToolPath = $null
    $normalizedSha1 = if ($CertSha1) { ($CertSha1 -replace '[^0-9A-Fa-f]', '').ToUpperInvariant() } else { "" }
    $normalizedSubject = if ($CertSubject) { $CertSubject.Trim() } else { "" }

    if (-not $Unsigned) {
        $SignToolPath = Find-SignTool
        if (-not $SignToolPath) {
            throw "signtool.exe not found (Windows 10/11 SDK). Pass -Unsigned for local unsigned packaging."
        }
    }

    Write-Host "=== Moonlight OBS Release Build ($TagName) ===" -ForegroundColor Cyan
    Write-Host "  CMake    : $CMakePath"
    Write-Host "  ISCC     : $IsccPath"
    Write-Host "  Signing  : $(if ($Unsigned) { 'DISABLED (-Unsigned)' } else { $SignToolPath })"
    Write-Host "  Repo     : $repoSlug"

    # 3. Configure & Build x64 RelWithDebInfo
    Write-Host "Configuring CMake preset 'windows-x64'..."
    & $CMakePath --preset windows-x64
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }

    Write-Host "Building moonlight-obs (RelWithDebInfo)..."
    & $CMakePath --build --preset windows-x64 --config RelWithDebInfo --parallel
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

    $BuildBinDir = Join-Path $RepoRoot "build_x64\RelWithDebInfo"
    $BuiltDll = Join-Path $BuildBinDir "moonlight-obs.dll"
    $BuiltPdb = Join-Path $BuildBinDir "moonlight-obs.pdb"
    $TestExe = Join-Path $BuildBinDir "moonlight-obs-tests.exe"

    if (-not (Test-Path -LiteralPath $BuiltDll)) {
        throw "Built plugin DLL not found: $BuiltDll"
    }

    # 4. Run automated test suite
    if (-not $SkipTests) {
        Write-Host "Running moonlight-obs automated verification suite..."
        $extraPaths = @()
        $depsBins = @(Get-ChildItem -Path (Join-Path $RepoRoot ".deps\obs-deps-*\bin") -Directory -ErrorAction SilentlyContinue)
        foreach ($d in $depsBins) { $extraPaths += $d.FullName }
        if (Test-Path "C:\Program Files\obs-studio\bin\64bit") {
            $extraPaths += "C:\Program Files\obs-studio\bin\64bit"
        }

        $prevPath = $env:PATH
        try {
            if ($extraPaths.Count -gt 0) {
                $env:PATH = ($extraPaths -join ";") + ";" + $env:PATH
            }
            & $TestExe
            if ($LASTEXITCODE -ne 0) {
                throw "moonlight-obs-tests.exe failed with exit code $LASTEXITCODE"
            }
        } finally {
            $env:PATH = $prevPath
        }
    } else {
        Write-Host "Skipping unit tests (-SkipTests)." -ForegroundColor Yellow
    }

    # 5. Prepare staging directory
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
    if (Test-Path -LiteralPath $StageDir) {
        Remove-Item -LiteralPath $StageDir -Recurse -Force
    }
    $StageBin = Join-Path $StageDir "bin\64bit"
    $StageLocale = Join-Path $StageDir "data\locale"
    New-Item -ItemType Directory -Path $StageBin, $StageLocale -Force | Out-Null

    $StageDll = Join-Path $StageBin "moonlight-obs.dll"
    Copy-Item -LiteralPath $BuiltDll -Destination $StageDll -Force
    Copy-Item -Path (Join-Path $RepoRoot "data\locale\*.ini") -Destination $StageLocale -Force

    # 6. Authenticode-sign the plugin DLL before zipping & compiling the installer
    if (-not $Unsigned) {
        Invoke-SignAndVerify `
            -SignToolPath $SignToolPath `
            -FilePath $StageDll `
            -Description "Moonlight OBS Plugin" `
            -Sha1Thumbprint $normalizedSha1 `
            -SubjectName $normalizedSubject `
            -PrimaryTimestampUrl $TimestampUrl `
            -BackupTimestampUrl $FallbackTimestampUrl
    }

    # 7. Package portable ZIP archive (drops straight into C:\ProgramData\obs-studio\plugins\)
    $PortableZip = Join-Path $DistDir "moonlight-obs-$Version-windows-x64.zip"
    if (Test-Path -LiteralPath $PortableZip) {
        Remove-Item -LiteralPath $PortableZip -Force
    }
    $ZipWrapDir = Join-Path $DistDir "_zipwrap"
    if (Test-Path -LiteralPath $ZipWrapDir) { Remove-Item -LiteralPath $ZipWrapDir -Recurse -Force }
    $ZipPluginRoot = Join-Path $ZipWrapDir "moonlight-obs"
    New-Item -ItemType Directory -Path $ZipPluginRoot -Force | Out-Null
    Copy-Item -Path (Join-Path $StageDir "*") -Destination $ZipPluginRoot -Recurse -Force
    Compress-Archive -Path $ZipPluginRoot -DestinationPath $PortableZip -CompressionLevel Optimal
    Remove-Item -LiteralPath $ZipWrapDir -Recurse -Force

    # 8. Compile Inno Setup installer
    $IssPath = Join-Path $RepoRoot "installer\moonlight-obs.iss"
    $InstallerPath = Join-Path $DistDir "MoonlightOBS-Setup-$Version.exe"
    if (Test-Path -LiteralPath $InstallerPath) {
        Remove-Item -LiteralPath $InstallerPath -Force
    }

    Write-Host "Compiling Inno Setup installer..."
    & $IsccPath "/DMyAppVersion=$Version" "/DStageDir=$StageDir" "/DOutputDirectory=$DistDir" $IssPath
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC.exe failed with exit code $LASTEXITCODE"
    }
    if (-not (Test-Path -LiteralPath $InstallerPath)) {
        throw "Expected installer not found after ISCC build: $InstallerPath"
    }

    # 9. Sign compiled installer
    if (-not $Unsigned) {
        Invoke-SignAndVerify `
            -SignToolPath $SignToolPath `
            -FilePath $InstallerPath `
            -Description "Moonlight OBS Setup" `
            -Sha1Thumbprint $normalizedSha1 `
            -SubjectName $normalizedSubject `
            -PrimaryTimestampUrl $TimestampUrl `
            -BackupTimestampUrl $FallbackTimestampUrl
    }

    # 10. Generate SHA256SUMS.txt
    $ChecksumsPath = Join-Path $DistDir "SHA256SUMS.txt"
    $checksumLines = @()
    foreach ($asset in @($InstallerPath, $PortableZip)) {
        $h = (Get-FileHash -LiteralPath $asset -Algorithm SHA256).Hash.ToLowerInvariant()
        $checksumLines += "$h  $(Split-Path -Leaf $asset)"
    }
    [System.IO.File]::WriteAllText($ChecksumsPath, ($checksumLines -join "`n") + "`n", (New-Object System.Text.UTF8Encoding($false)))

    Write-Host ""
    Write-Host "Release assets ready in ${DistDir}:" -ForegroundColor Green
    foreach ($asset in @($InstallerPath, $PortableZip, $ChecksumsPath)) {
        if (Test-Path -LiteralPath $asset) {
            $item = Get-Item -LiteralPath $asset
            $mb = [Math]::Round($item.Length / 1MB, 2)
            $hash = (Get-FileHash -LiteralPath $asset -Algorithm SHA256).Hash.ToLowerInvariant()
            Write-Host ("  - {0} ({1:N2} MB / {2:N0} bytes) sha256:{3}" -f $item.Name, $mb, $item.Length, $hash)
        }
    }

    # 11. Tag & Publish GitHub Release unless -NoPublish
    if (-not $NoPublish) {
        $headProbe = Invoke-NativeProbe -Executable "git" -Arguments @("rev-parse", "HEAD")
        if ($headProbe.ExitCode -ne 0) {
            throw "Could not resolve HEAD commit: $($headProbe.Output)"
        }
        $headCommit = $headProbe.Output.Trim()

        $tagProbe = Invoke-NativeProbe -Executable "git" -Arguments @("rev-parse", "--verify", "refs/tags/$TagName")
        if ($tagProbe.ExitCode -ne 0) {
            Write-Host "Creating annotated git tag $TagName..."
            $tagCreate = Invoke-NativeProbe -Executable "git" -Arguments @("tag", "-a", $TagName, "-m", "Moonlight OBS $TagName")
            if ($tagCreate.ExitCode -ne 0) {
                throw "git tag failed ($($tagCreate.ExitCode)): $($tagCreate.Output)"
            }
        } else {
            $tagCommitProbe = Invoke-NativeProbe -Executable "git" -Arguments @("rev-parse", "$TagName^{commit}")
            if ($tagCommitProbe.ExitCode -ne 0 -or $tagCommitProbe.Output.Trim() -ne $headCommit) {
                throw "Local tag '$TagName' already exists at '$($tagCommitProbe.Output.Trim())' instead of HEAD '$headCommit'."
            }
            Write-Host "Reusing existing local git tag $TagName at HEAD."
        }

        Write-Host "Pushing tag $TagName to origin..."
        $pushProbe = Invoke-NativeProbe -Executable "git" -Arguments @("push", "origin", $TagName)
        if ($pushProbe.ExitCode -ne 0) {
            throw "git push origin $TagName failed ($($pushProbe.ExitCode)): $($pushProbe.Output)"
        }

        $ghArgs = @(
            "release", "create", $TagName,
            "--repo", $repoSlug,
            "--title", "Moonlight OBS $TagName",
            "--generate-notes"
        )
        if ($Draft) { $ghArgs += "--draft" }
        $ghArgs += @($InstallerPath, $PortableZip, $ChecksumsPath)

        $kind = if ($Draft) { "draft GitHub Release" } else { "GitHub Release" }
        Write-Host "Publishing $kind $TagName to $repoSlug..."
        $ghProbe = Invoke-NativeProbe -Executable "gh" -Arguments $ghArgs
        if ($ghProbe.Output) {
            Write-Host $ghProbe.Output
        }
        if ($ghProbe.ExitCode -ne 0) {
            throw "gh release create failed ($($ghProbe.ExitCode)): $($ghProbe.Output)"
        }

        Write-Host "Published $kind $TagName successfully." -ForegroundColor Green
    } else {
        Write-Host "Skipped git tag push and GitHub Release creation (-NoPublish)." -ForegroundColor Yellow
    }
}
finally {
    if (Test-Path -LiteralPath $StageDir) {
        Remove-Item -LiteralPath $StageDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    Pop-Location
}
