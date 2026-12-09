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
    [switch]$Unsigned,
    [switch]$WindowsOnly,
    [long]$CiRunId = 0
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

function Resolve-CrossPlatformCiAssets {
    param(
        [string]$RepoSlug,
        [string]$HeadCommit,
        [string]$Version,
        [string]$DistDir,
        [string]$CiTempDir,
        [long]$ExplicitRunId
    )

    $runId = $ExplicitRunId
    if ($runId -le 0) {
        Write-Host "Looking up green GitHub Actions CI run for commit $HeadCommit..." -ForegroundColor Cyan
        $listProbe = Invoke-NativeProbe -Executable "gh" -Arguments @(
            "run", "list",
            "--repo", $RepoSlug,
            "--commit", $HeadCommit,
            "--workflow", "release.yml",
            "--status", "completed",
            "--limit", "10",
            "--json", "databaseId,conclusion,status,headSha,url"
        )
        if ($listProbe.ExitCode -ne 0) {
            throw "gh run list failed ($($listProbe.ExitCode)): $($listProbe.Output)"
        }
        $runs = @()
        if ($listProbe.Output) {
            $parsed = $listProbe.Output | ConvertFrom-Json
            if ($parsed -is [System.Array]) { $runs = $parsed } elseif ($parsed) { $runs = @($parsed) }
        }
        $match = $runs | Where-Object { $_.conclusion -eq "success" -and $_.headSha -eq $HeadCommit } | Select-Object -First 1
        if (-not $match) {
            throw "No green GitHub Actions CI run found for HEAD commit $HeadCommit yet. Push HEAD to GitHub and wait for Windows, Linux, and macOS jobs in Actions to pass, then re-run (or pass -WindowsOnly to publish Windows alone)."
        }
        $runId = [long]$match.databaseId
        Write-Host "  Matched green CI run #$runId ($($match.url))" -ForegroundColor Green
    } else {
        Write-Host "Using explicit GitHub Actions CI run #$runId..." -ForegroundColor Cyan
    }

    if (Test-Path -LiteralPath $CiTempDir) {
        Remove-Item -LiteralPath $CiTempDir -Recurse -Force
    }
    New-Item -ItemType Directory -Path $CiTempDir -Force | Out-Null

    $specs = @(
        @{
            Label        = "Linux x86_64"
            ArtifactName = "moonlight-obs-linux-x86_64"
            SubDir       = "linux"
            SumsFile     = "SHA256SUMS-linux.txt"
            RequiredExts = @(".deb", ".tar.gz")
        },
        @{
            Label        = "macOS Universal"
            ArtifactName = "moonlight-obs-macos-universal"
            SubDir       = "macos"
            SumsFile     = "SHA256SUMS-macos.txt"
            RequiredExts = @(".pkg", ".zip")
        }
    )

    $verifiedPaths = @()
    foreach ($sp in $specs) {
        $sub = Join-Path $CiTempDir $sp.SubDir
        New-Item -ItemType Directory -Path $sub -Force | Out-Null
        Write-Host "Downloading $($sp.Label) artifact '$($sp.ArtifactName)' from CI run #$runId..."
        $dlProbe = Invoke-NativeProbe -Executable "gh" -Arguments @(
            "run", "download", "$runId",
            "--repo", $RepoSlug,
            "-n", $sp.ArtifactName,
            "-D", $sub
        )
        if ($dlProbe.ExitCode -ne 0) {
            throw "Failed to download $($sp.Label) CI artifact '$($sp.ArtifactName)' from run #${runId}: $($dlProbe.Output)"
        }

        $sumsPath = Join-Path $sub $sp.SumsFile
        if (-not (Test-Path -LiteralPath $sumsPath)) {
            throw "Missing checksum manifest $($sp.SumsFile) in $($sp.ArtifactName)"
        }

        $lines = @(Get-Content -LiteralPath $sumsPath -Encoding UTF8 | Where-Object { $_.Trim().Length -gt 0 })
        if ($lines.Count -lt 2) {
            throw "Checksum manifest $($sp.SumsFile) has too few entries ($($lines.Count))"
        }

        $foundNames = @()
        foreach ($line in $lines) {
            if ($line -notmatch '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
                throw "Malformed checksum line in $($sp.SumsFile): $line"
            }
            $expectedHash = $Matches[1].ToLowerInvariant()
            $fileName = $Matches[2].Trim()
            if ($fileName.Contains("/") -or $fileName.Contains("\") -or $fileName.Contains("..")) {
                throw "Unsafe filename in $($sp.SumsFile): $fileName"
            }
            if ($fileName -notlike "*$Version*") {
                throw "Artifact '$fileName' in $($sp.SumsFile) does not match target version '$Version'"
            }
            $filePath = Join-Path $sub $fileName
            if (-not (Test-Path -LiteralPath $filePath)) {
                throw "File listed in $($sp.SumsFile) is missing from artifact: $fileName"
            }
            $actualHash = (Get-FileHash -LiteralPath $filePath -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actualHash -ne $expectedHash) {
                throw "SHA-256 mismatch for ${fileName}: expected $expectedHash, got $actualHash"
            }
            $foundNames += $fileName
        }

        foreach ($ext in $sp.RequiredExts) {
            if (-not ($foundNames | Where-Object { $_.EndsWith($ext, [System.StringComparison]::OrdinalIgnoreCase) })) {
                throw "Missing required '$ext' package in $($sp.ArtifactName) (found: $($foundNames -join ', '))"
            }
        }

        foreach ($name in ($foundNames + @($sp.SumsFile))) {
            $src = Join-Path $sub $name
            $dst = Join-Path $DistDir $name
            Copy-Item -LiteralPath $src -Destination $dst -Force
            $verifiedPaths += $dst
            Write-Host "  Verified $($sp.Label): $name" -ForegroundColor Green
        }
    }

    return $verifiedPaths
}

Push-Location $RepoRoot
$DistDir = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "stage"
$CiTempDir = Join-Path $DistDir "_ci_artifacts"

try {
    $buildspecPath = Join-Path $RepoRoot "buildspec.json"
    $spec = Get-Content -Path $buildspecPath -Raw | ConvertFrom-Json
    $specVersion = Get-BuildspecVersion -BuildspecPath $buildspecPath
    if (-not $Version) {
        $Version = $specVersion
    }
    if ($Version -notmatch $SemverRegex) {
        throw "Invalid -Version '$Version'. Expected semver like '0.2.0'."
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

    Write-Host "=== Moonlight OBS Universal Release Build ($TagName) ===" -ForegroundColor Cyan
    Write-Host "  CMake    : $CMakePath"
    Write-Host "  ISCC     : $IsccPath"
    Write-Host "  Signing  : $(if ($Unsigned) { 'DISABLED (-Unsigned)' } else { $SignToolPath })"
    Write-Host "  Repo     : $repoSlug"

    # 3. Configure & Build x64 RelWithDebInfo
    Write-Host "Configuring CMake preset 'windows-x64'..."
    & $CMakePath --preset windows-x64
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }

    Write-Host "Building universal plugin (FF7 + FF8 backends) and Gaming PC Sender..."
    & $CMakePath --build --preset windows-x64 --config RelWithDebInfo --parallel
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

    $BuildBinDir = Join-Path $RepoRoot "build_x64\RelWithDebInfo"
    $BuiltDll = Join-Path $BuildBinDir "moonlight-obs.dll"
    $BuiltFf7 = Join-Path $BuildBinDir "moonlight-dec-ff7.dll"
    $BuiltFf8 = Join-Path $BuildBinDir "moonlight-dec-ff8.dll"
    $BuiltSender = Join-Path $BuildBinDir "MoonlightOBS-Sender.exe"
    $TestExe = Join-Path $BuildBinDir "moonlight-obs-tests.exe"

    foreach ($req in @($BuiltDll, $BuiltFf7, $BuiltFf8, $BuiltSender)) {
        if (-not (Test-Path -LiteralPath $req)) {
            throw "Built release binary not found: $req"
        }
    }

    # 4. Run automated verification suite against BOTH FFmpeg 7 (OBS 31/32) AND FFmpeg 8 (OBS 33)
    if (-not $SkipTests) {
        $ff7Bin = Join-Path $RepoRoot ".deps\obs-deps-$($spec.dependencies.prebuilt.version)-x64\bin"
        $ff8Bin = Join-Path $RepoRoot ".deps\obs-deps-$($spec.dependencies.'prebuilt-ff8'.version)-x64\bin"

        $prevPath = $env:PATH
        $prevBackend = $env:MOONLIGHT_OBS_CODEC_BACKEND
        try {
            Write-Host "Running automated suite (FFmpeg 7 backend / OBS 31-32)..."
            $env:PATH = "$ff7Bin;$prevPath"
            $env:MOONLIGHT_OBS_CODEC_BACKEND = "ff7"
            & $TestExe
            if ($LASTEXITCODE -ne 0) { throw "moonlight-obs-tests.exe (FFmpeg 7) failed ($LASTEXITCODE)" }

            Write-Host "Running automated suite (FFmpeg 8 backend / OBS 33)..."
            $env:PATH = "$ff8Bin;$prevPath"
            $env:MOONLIGHT_OBS_CODEC_BACKEND = "ff8"
            & $TestExe
            if ($LASTEXITCODE -ne 0) { throw "moonlight-obs-tests.exe (FFmpeg 8) failed ($LASTEXITCODE)" }
        } finally {
            $env:PATH = $prevPath
            $env:MOONLIGHT_OBS_CODEC_BACKEND = $prevBackend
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
    $StageSenderDir = Join-Path $StageDir "sender"
    New-Item -ItemType Directory -Path $StageBin, $StageLocale, $StageSenderDir -Force | Out-Null

    $StageDll = Join-Path $StageBin "moonlight-obs.dll"
    $StageFf7 = Join-Path $StageBin "moonlight-dec-ff7.dll"
    $StageFf8 = Join-Path $StageBin "moonlight-dec-ff8.dll"
    $StageSenderExe = Join-Path $StageSenderDir "MoonlightOBS-Sender.exe"

    Copy-Item -LiteralPath $BuiltDll -Destination $StageDll -Force
    Copy-Item -LiteralPath $BuiltFf7 -Destination $StageFf7 -Force
    Copy-Item -LiteralPath $BuiltFf8 -Destination $StageFf8 -Force
    Copy-Item -Path (Join-Path $RepoRoot "data\locale\*.ini") -Destination $StageLocale -Force
    Copy-Item -LiteralPath $BuiltSender -Destination $StageSenderExe -Force

    # 6. Authenticode-sign ALL plugin DLLs and the Gaming PC Sender EXE before packaging
    if (-not $Unsigned) {
        $toSign = @(
            @{ Path = $StageDll; Desc = "Moonlight OBS Plugin" },
            @{ Path = $StageFf7; Desc = "Moonlight OBS FFmpeg 7 Decoder Backend" },
            @{ Path = $StageFf8; Desc = "Moonlight OBS FFmpeg 8 Decoder Backend" },
            @{ Path = $StageSenderExe; Desc = "Moonlight OBS Sender" }
        )
        foreach ($s in $toSign) {
            Invoke-SignAndVerify `
                -SignToolPath $SignToolPath `
                -FilePath $s.Path `
                -Description $s.Desc `
                -Sha1Thumbprint $normalizedSha1 `
                -SubjectName $normalizedSubject `
                -PrimaryTimestampUrl $TimestampUrl `
                -BackupTimestampUrl $FallbackTimestampUrl
        }
    }

    # 7. Package portable Streaming PC ZIP archive (standard OBS Studio root drag-and-drop layout:
    #    obs-plugins\64bit\ + data\obs-plugins\moonlight-obs\locale\; works for both portable OBS --portable
    #    and standard C:\Program Files\obs-studio\ installs; portable OBS intentionally ignores ProgramData.)
    $PortableZip = Join-Path $DistDir "moonlight-obs-$Version-windows-x64.zip"
    if (Test-Path -LiteralPath $PortableZip) {
        Remove-Item -LiteralPath $PortableZip -Force
    }
    $ZipWrapDir = Join-Path $DistDir "_zipwrap"
    if (Test-Path -LiteralPath $ZipWrapDir) { Remove-Item -LiteralPath $ZipWrapDir -Recurse -Force }
    $ZipObsBin = Join-Path $ZipWrapDir "obs-plugins\64bit"
    $ZipObsLocale = Join-Path $ZipWrapDir "data\obs-plugins\moonlight-obs\locale"
    New-Item -ItemType Directory -Path $ZipObsBin, $ZipObsLocale -Force | Out-Null
    Copy-Item -Path (Join-Path $StageBin "*") -Destination $ZipObsBin -Force
    Copy-Item -Path (Join-Path $StageLocale "*") -Destination $ZipObsLocale -Force
    Compress-Archive -Path (Join-Path $ZipWrapDir "*") -DestinationPath $PortableZip -CompressionLevel Optimal
    Remove-Item -LiteralPath $ZipWrapDir -Recurse -Force

    # 8. Compile unified Gaming PC + Streaming PC Inno Setup installer
    $IssPath = Join-Path $RepoRoot "installer\moonlight-obs.iss"
    $InstallerPath = Join-Path $DistDir "MoonlightOBS-Setup-$Version.exe"
    if (Test-Path -LiteralPath $InstallerPath) {
        Remove-Item -LiteralPath $InstallerPath -Force
    }

    Write-Host "Compiling unified Inno Setup installer..."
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

        # Pull and SHA-256 verify Linux + macOS packages from the matching green CI run BEFORE creating/pushing git tag
        $crossPlatformAssets = @()
        if (-not $WindowsOnly) {
            $crossPlatformAssets = Resolve-CrossPlatformCiAssets `
                -RepoSlug $repoSlug `
                -HeadCommit $headCommit `
                -Version $Version `
                -DistDir $DistDir `
                -CiTempDir $CiTempDir `
                -ExplicitRunId $CiRunId
        } else {
            Write-Host "Skipping Linux and macOS CI artifacts (-WindowsOnly)." -ForegroundColor Yellow
        }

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
            "--title", "Moonlight OBS $TagName"
        )

        # Prefer matching section from CHANGELOG.md when present so published releases get clean notes automatically
        $notesFilePath = $null
        $changelogPath = Join-Path $RepoRoot "CHANGELOG.md"
        if (Test-Path -LiteralPath $changelogPath) {
            $clText = Get-Content -LiteralPath $changelogPath -Raw -Encoding UTF8
            $escapedVer = [regex]::Escape($Version)
            $m = [regex]::Match($clText, "(?ms)^## \[$escapedVer\][^\r\n]*\r?\n(.*?)(?=^## \[|\z)")
            if ($m.Success -and $m.Groups[1].Value.Trim().Length -gt 0) {
                $sectionText = ($m.Groups[1].Value.Trim() -replace '(\r?\n)+---\s*$', '').Trim()
                $downloadsSection = "### Downloads`n`n" +
                    "**Windows (x64, Signed):**`n" +
                    "- **``MoonlightOBS-Setup-$Version.exe``** (Recommended): Signed Windows installer for both your **Gaming PC** and **Streaming PC** (OBS Studio 31.1 / 32 / 33).`n" +
                    "- **``moonlight-obs-$Version-windows-x64.zip``**: Portable Streaming PC OBS plugin archive (extract ``obs-plugins`` and ``data`` directly into your portable or installed OBS Studio root folder).`n" +
                    "- **``SHA256SUMS.txt``**: SHA-256 checksums for Windows release files.`n"
                if ($crossPlatformAssets.Count -gt 0) {
                    $debLeaf = ($crossPlatformAssets | Where-Object { $_.EndsWith(".deb") } | Select-Object -First 1 | Split-Path -Leaf)
                    $tarLeaf = ($crossPlatformAssets | Where-Object { $_.EndsWith(".tar.gz") } | Select-Object -First 1 | Split-Path -Leaf)
                    $pkgLeaf = ($crossPlatformAssets | Where-Object { $_.EndsWith(".pkg") } | Select-Object -First 1 | Split-Path -Leaf)
                    $macZipLeaf = ($crossPlatformAssets | Where-Object { $_.EndsWith("-macos-universal.zip") } | Select-Object -First 1 | Split-Path -Leaf)
                    $downloadsSection += "`n**Linux (x86_64, Ubuntu 24.04+ / Portable):**`n" +
                        "- **``$debLeaf``**: Debian/Ubuntu package installing both the OBS Studio plugin and the **Moonlight OBS Sender** Qt6 Gaming PC companion app.`n" +
                        "- **``$tarLeaf``**: Portable Linux bundle with ``install-user.sh`` for Arch, Fedora, SteamOS, and other distros.`n" +
                        "- **``SHA256SUMS-linux.txt``**: SHA-256 checksums for Linux release files.`n" +
                        "`n**macOS (Universal Apple Silicon + Intel, OBS Studio 31.1 / 32 / 33):**`n" +
                        "- **``$pkgLeaf``**: Universal macOS OBS Studio plugin installer (installs into ``~/Library/Application Support/obs-studio/plugins/``).`n" +
                        "- **``$macZipLeaf``**: Portable Universal ``moonlight-obs.plugin`` bundle.`n" +
                        "- **``SHA256SUMS-macos.txt``**: SHA-256 checksums for macOS release files.`n" +
                        "- *macOS Gatekeeper note: macOS packages are ad-hoc signed (not Apple notarized yet). Right-click the ``.pkg`` -> **Open** (or allow in **System Settings -> Privacy & Security**), and if macOS blocks the plugin on first OBS launch, run ``xattr -dr com.apple.quarantine ~/Library/Application\ Support/obs-studio/plugins/moonlight-obs.plugin``.*`n"
                }
                $body = "## What's New in Moonlight OBS $TagName`n`n" + $sectionText + "`n`n" + $downloadsSection
                $notesFilePath = Join-Path $DistDir "release-notes-$TagName.md"
                [System.IO.File]::WriteAllText($notesFilePath, $body, (New-Object System.Text.UTF8Encoding($false)))
            }
        }
        if ($notesFilePath) {
            $ghArgs += @("--notes-file", $notesFilePath)
        } else {
            $ghArgs += "--generate-notes"
        }
        if ($Draft) { $ghArgs += "--draft" }
        $allUploadAssets = @($InstallerPath, $PortableZip, $ChecksumsPath) + $crossPlatformAssets
        $ghArgs += $allUploadAssets

        $kind = if ($Draft) { "draft GitHub Release" } else { "GitHub Release" }
        Write-Host "Publishing $kind $TagName to $repoSlug ($($allUploadAssets.Count) assets)..."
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
    if (Test-Path -LiteralPath $CiTempDir) {
        Remove-Item -LiteralPath $CiTempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    Pop-Location
}
