<#
.SYNOPSIS
    Builds the WinLite++ NSIS Setup installer and writes its SHA-256 checksum.
.DESCRIPTION
    Reproducible release build script:
      1. Optionally builds winlite-pp.exe and winlite-pp-hook.dll in Release mode via CMake + Ninja (skip with -SkipBuild).
      2. Ensures branding assets exist in installer/ (generates them if missing).
      3. Runs makensis with /DVERSION and /DVERSION_QUAD to produce dist\WinLitePP-Setup-<Version>.exe.
      4. Writes dist\WinLitePP-Setup-<Version>.exe.sha256 in standard "<hash>  <filename>" format.
.PARAMETER Version
    Release version string (e.g. "1.0.0").
.PARAMETER SkipBuild
    Skip CMake configure/build and package the existing build\winlite-pp.exe and build\winlite-pp-hook.dll.
.PARAMETER BuildDir
    CMake build directory relative to repo root (or absolute). Default: "build".
.PARAMETER OutDir
    Output directory for the installer and checksum relative to repo root (or absolute). Default: "dist".
#>
[CmdletBinding()]
param(
    [string]$Version = "1.0.0",
    [switch]$SkipBuild,
    [string]$BuildDir = "build",
    [string]$OutDir = "dist"
)

$ErrorActionPreference = "Stop"

if ($Version -notmatch '^(\d+)\.(\d+)\.(\d+)(?:-[0-9A-Za-z.-]+)?$') {
    throw "Invalid version '$Version'. Expected semantic version like '1.0.0' or '1.0.0-rc.1'."
}
$VersionQuad = "$($Matches[1]).$($Matches[2]).$($Matches[3]).0"

$scriptDir = $PSScriptRoot
$repoRoot  = Split-Path -Parent $scriptDir

$resolvedBuildDir = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repoRoot $BuildDir }
$resolvedOutDir   = if ([System.IO.Path]::IsPathRooted($OutDir))   { $OutDir }   else { Join-Path $repoRoot $OutDir }

# Step 1: Build Release executable (unless -SkipBuild)
if (-not $SkipBuild) {
    foreach ($tool in @("cmake", "ninja")) {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
            throw "'$tool' not found in PATH. Install w64devkit or pass -SkipBuild to use an existing binary."
        }
    }

    $cacheFile = Join-Path $resolvedBuildDir "CMakeCache.txt"
    $needsConfigure = -not (Test-Path $cacheFile)
    if (-not $needsConfigure) {
        $cacheLine = Select-String -Path $cacheFile -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($cacheLine) {
            $cachedRoot = $cacheLine.Matches[0].Groups[1].Value.Replace('/', '\').TrimEnd('\')
            $currentRoot = $repoRoot.Replace('/', '\').TrimEnd('\')
            if ($cachedRoot -ine $currentRoot) {
                Write-Host "[1/4] Detected stale CMake cache ($cachedRoot != $currentRoot); reconfiguring..." -ForegroundColor Yellow
                Remove-Item -Path $cacheFile -Force -ErrorAction SilentlyContinue
                $cmakeFilesDir = Join-Path $resolvedBuildDir "CMakeFiles"
                if (Test-Path $cmakeFilesDir) {
                    Remove-Item -Path $cmakeFilesDir -Recurse -Force -ErrorAction SilentlyContinue
                }
                $needsConfigure = $true
            }
        }
    }

    if ($needsConfigure) {
        Write-Host "[1/4] Configuring Release build in '$resolvedBuildDir'..." -ForegroundColor Cyan
        & cmake -S $repoRoot -B $resolvedBuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release
        if ($LASTEXITCODE -ne 0) { throw "CMake configure failed (exit $LASTEXITCODE)." }
    } else {
        Write-Host "[1/4] Using existing CMake cache in '$resolvedBuildDir'..." -ForegroundColor Cyan
    }

    Write-Host "[1/4] Building WinLite++ (Release)..." -ForegroundColor Cyan
    & cmake --build $resolvedBuildDir --config Release
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed (exit $LASTEXITCODE)." }
} else {
    Write-Host "[1/4] Skipping CMake build (-SkipBuild)." -ForegroundColor Yellow
}

# Step 2: Validate required inputs and ensure installer assets exist
$exePath     = Join-Path $resolvedBuildDir "winlite-pp.exe"
$hookDllPath = Join-Path $resolvedBuildDir "winlite-pp-hook.dll"
$nsiScript   = Join-Path $scriptDir "winlite-pp.nsi"

foreach ($req in @(
    $exePath,
    $hookDllPath,
    $nsiScript,
    (Join-Path $repoRoot "README.md")
)) {
    if (-not (Test-Path $req)) {
        throw "Required file not found: $req"
    }
}

$assetFiles = @(
    (Join-Path $scriptDir "winlite-pp.ico"),
    (Join-Path $scriptDir "welcome.bmp"),
    (Join-Path $scriptDir "header.bmp")
)
if ($assetFiles | Where-Object { -not (Test-Path $_) }) {
    Write-Host "[2/4] Generating missing installer assets..." -ForegroundColor Cyan
    & (Join-Path $scriptDir "generate-assets.ps1") -OutDir $scriptDir
    if ($LASTEXITCODE -ne 0) { throw "Asset generation failed." }
} else {
    Write-Host "[2/4] Using existing installer assets in '$scriptDir'." -ForegroundColor Cyan
}

# Step 3: Build NSIS installer
if (-not (Get-Command makensis -ErrorAction SilentlyContinue)) {
    throw "'makensis' not found in PATH."
}

New-Item -ItemType Directory -Path $resolvedOutDir -Force | Out-Null

$outFileName = "WinLitePP-Setup-$Version.exe"
$outFile     = Join-Path $resolvedOutDir $outFileName
$shaFile     = "$outFile.sha256"

Write-Host "[3/4] Running makensis -> '$outFile'..." -ForegroundColor Cyan
$nsisArgs = @(
    "/V3",
    "/DVERSION=$Version",
    "/DVERSION_QUAD=$VersionQuad",
    "/DSOURCE_DIR=$repoRoot",
    "/DEXE_PATH=$exePath",
    "/DHOOK_DLL_PATH=$hookDllPath",
    "/DOUT_FILE=$outFile",
    $nsiScript
)
& makensis @nsisArgs
if ($LASTEXITCODE -ne 0) { throw "makensis failed (exit $LASTEXITCODE)." }

if (-not (Test-Path $outFile)) {
    throw "Expected installer output was not created: $outFile"
}

# Step 4: Write SHA-256 checksum file (UTF-8 no BOM, LF newline)
Write-Host "[4/4] Computing SHA-256 checksum..." -ForegroundColor Cyan
$hash = (Get-FileHash -Algorithm SHA256 -Path $outFile).Hash.ToLowerInvariant()
$shaContent = "$hash  $outFileName`n"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($shaFile, $shaContent, $utf8NoBom)

$item = Get-Item $outFile
Write-Host ""
Write-Host "Build complete!" -ForegroundColor Green
Write-Host "  Installer : $($item.FullName)"
Write-Host "  Size      : $($item.Length) bytes ($([Math]::Round($item.Length / 1MB, 2)) MB)"
Write-Host "  SHA-256   : $hash"
Write-Host "  Checksum  : $shaFile"
