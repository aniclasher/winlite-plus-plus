<#
.SYNOPSIS
    Installs or removes the optional Open-Shell-style uiAccess="true" build of WinLite++.
.DESCRIPTION
    Windows requires uiAccess="true" binaries to be both digitally signed by a trusted
    certificate and located under a secure system path (such as Program Files).

    This script transparently performs the following steps (requiring Administrator):
      1. Builds winlite-pp.exe + winlite-pp-hook.dll with -DWINLITE_UIACCESS=ON (unless -ExePath is given).
      2. Creates (or reuses) a local self-signed code-signing certificate named
         "WinLite++ Local UIAccess" (CN=WinLite++ Local UIAccess).
      3. Trusts that certificate in LocalMachine\Root and LocalMachine\TrustedPublisher.
      4. Signs the executable (and hook DLL if present) with the local certificate.
      5. Installs the signed binaries to "C:\Program Files\WinLitePP\".

    Running with -Uninstall removes "C:\Program Files\WinLitePP" and deletes the
    "WinLite++ Local UIAccess" certificate from LocalMachine\My, Root, and TrustedPublisher.
.PARAMETER ExePath
    Optional path to an already-built winlite-pp.exe compiled with -DWINLITE_UIACCESS=ON.
.PARAMETER BuildDir
    Build directory used when compiling automatically (default: build-uiaccess).
.PARAMETER Uninstall
    Removes the installed folder and deletes the local UIAccess certificate.
#>
[CmdletBinding()]
param(
    [string]$ExePath = "",
    [string]$BuildDir = "build-uiaccess",
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"

$InstallDir  = Join-Path $env:ProgramFiles "WinLitePP"
$InstallExe  = Join-Path $InstallDir "winlite-pp.exe"
$InstallHook = Join-Path $InstallDir "winlite-pp-hook.dll"
$CertSubject = "CN=WinLite++ Local UIAccess"
$CertFriendlyName = "WinLite++ Local UIAccess"

# Verify Administrator privileges
$identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Administrator privileges are required. Re-run this script from an elevated PowerShell window."
}

function Remove-LocalUIAccessCerts {
    $stores = @("Cert:\LocalMachine\My", "Cert:\LocalMachine\Root", "Cert:\LocalMachine\TrustedPublisher")
    $removed = 0
    foreach ($storePath in $stores) {
        $certs = Get-ChildItem -Path $storePath -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq $CertSubject -or $_.FriendlyName -eq $CertFriendlyName }
        foreach ($c in $certs) {
            Remove-Item -Path (Join-Path $storePath $c.Thumbprint) -Force -ErrorAction SilentlyContinue
            $removed++
        }
    }
    return $removed
}

if ($Uninstall) {
    Write-Host "Removing WinLite++ UIAccess installation..." -ForegroundColor Cyan

    if (Get-Process -Name "winlite-pp" -ErrorAction SilentlyContinue) {
        Write-Host "Stopping running winlite-pp process..." -ForegroundColor Yellow
        Stop-Process -Name "winlite-pp" -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }

    if (Test-Path $InstallDir) {
        Remove-Item -Path $InstallDir -Recurse -Force
        Write-Host "Removed folder: $InstallDir" -ForegroundColor Green
    } else {
        Write-Host "Install folder not found: $InstallDir" -ForegroundColor Yellow
    }

    $removedCerts = Remove-LocalUIAccessCerts
    if ($removedCerts -gt 0) {
        Write-Host "Removed $removedCerts certificate entry/entries for '$CertSubject'." -ForegroundColor Green
    } else {
        Write-Host "No '$CertSubject' certificates found." -ForegroundColor Yellow
    }
    exit 0
}

$scriptDir = Split-Path -Parent $PSCommandPath

# Step 1: Locate or build the uiAccess="true" executable
if (-not $ExePath) {
    $resolvedBuildDir = if ([System.IO.Path]::IsPathRooted($BuildDir)) {
        $BuildDir
    } else {
        Join-Path $scriptDir $BuildDir
    }

    Write-Host "[1/5] Building WinLite++ with -DWINLITE_UIACCESS=ON in '$resolvedBuildDir'..." -ForegroundColor Cyan
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        throw "cmake not found in PATH. Build manually or pass -ExePath <path>."
    }

    & cmake -S $scriptDir -B $resolvedBuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release -DWINLITE_UIACCESS=ON
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)." }

    & cmake --build $resolvedBuildDir
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)." }

    $ExePath = Join-Path $resolvedBuildDir "winlite-pp.exe"
}

if (-not (Test-Path $ExePath)) {
    throw "Executable not found: $ExePath"
}
$ExePath = (Resolve-Path $ExePath).Path
$HookPath = Join-Path (Split-Path -Parent $ExePath) "winlite-pp-hook.dll"

# Step 2: Create or reuse local self-signed code-signing certificate
Write-Host "[2/5] Preparing local self-signed certificate '$CertSubject'..." -ForegroundColor Cyan
$cert = Get-ChildItem -Path "Cert:\LocalMachine\My" -ErrorAction SilentlyContinue |
    Where-Object { $_.Subject -eq $CertSubject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(7) } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if (-not $cert) {
    $cert = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject $CertSubject `
        -FriendlyName $CertFriendlyName `
        -CertStoreLocation "Cert:\LocalMachine\My" `
        -KeyAlgorithm RSA `
        -KeyLength 2048 `
        -HashAlgorithm SHA256 `
        -NotAfter (Get-Date).AddYears(5)
    Write-Host "  Created new certificate: $($cert.Thumbprint)" -ForegroundColor Green
} else {
    Write-Host "  Reusing existing certificate: $($cert.Thumbprint)" -ForegroundColor Yellow
}

# Step 3: Trust certificate in LocalMachine\Root and LocalMachine\TrustedPublisher
Write-Host "[3/5] Trusting certificate in LocalMachine\Root and LocalMachine\TrustedPublisher..." -ForegroundColor Cyan
$tmpCer = Join-Path ([System.IO.Path]::GetTempPath()) ("winlite-uiaccess-" + $cert.Thumbprint + ".cer")
try {
    Export-Certificate -Cert $cert -FilePath $tmpCer -Force | Out-Null

    foreach ($destStore in @("Cert:\LocalMachine\Root", "Cert:\LocalMachine\TrustedPublisher")) {
        $already = Get-ChildItem -Path $destStore -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $already) {
            Import-Certificate -FilePath $tmpCer -CertStoreLocation $destStore | Out-Null
            Write-Host "  Imported into $destStore" -ForegroundColor Green
        } else {
            Write-Host "  Already trusted in $destStore" -ForegroundColor Yellow
        }
    }
} finally {
    if (Test-Path $tmpCer) {
        Remove-Item -Path $tmpCer -Force -ErrorAction SilentlyContinue
    }
}

# Step 4: Copy binaries to C:\Program Files\WinLitePP\
Write-Host "[4/5] Installing to '$InstallDir'..." -ForegroundColor Cyan
if (Get-Process -Name "winlite-pp" -ErrorAction SilentlyContinue) {
    Write-Host "  Stopping running winlite-pp process..." -ForegroundColor Yellow
    Stop-Process -Name "winlite-pp" -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
}
New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
Copy-Item -Path $ExePath -Destination $InstallExe -Force
if (Test-Path $HookPath) {
    Copy-Item -Path $HookPath -Destination $InstallHook -Force
}

# Step 5: Sign the installed binaries
Write-Host "[5/5] Signing installed binaries..." -ForegroundColor Cyan
$sig = Set-AuthenticodeSignature -FilePath $InstallExe -Certificate $cert -HashAlgorithm SHA256
if ($sig.Status -ne "Valid") {
    throw "Code signing verification failed with status '$($sig.Status)': $($sig.StatusMessage)"
}
if (Test-Path $InstallHook) {
    $hookSig = Set-AuthenticodeSignature -FilePath $InstallHook -Certificate $cert -HashAlgorithm SHA256
    if ($hookSig.Status -ne "Valid") {
        Write-Warning "Hook DLL signing status: $($hookSig.Status)"
    }
}

Write-Host ""
Write-Host "WinLite++ UIAccess installation complete!" -ForegroundColor Green
Write-Host "  Executable : $InstallExe"
if (Test-Path $InstallHook) {
    Write-Host "  Hook DLL   : $InstallHook"
}
Write-Host "  Certificate: $CertSubject ($($cert.Thumbprint))"
Write-Host "  Trusted in : LocalMachine\Root, LocalMachine\TrustedPublisher"
Write-Host "  Signature  : $($sig.Status)"
Write-Host ""
Write-Host "To uninstall later, run: .\install-uiaccess.ps1 -Uninstall" -ForegroundColor DarkGray
