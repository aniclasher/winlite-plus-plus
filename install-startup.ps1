<#
.SYNOPSIS
    Installs or removes the WinLite++ zero-delay elevated logon scheduled task.
.DESCRIPTION
    Creates a Windows Task Scheduler task named "WinLitePP" with:
      - RunLevel = Highest (full UIPI / admin-window parity)
      - LogonTrigger with Delay = PT0S and Priority = 2 (instant zero-delay startup under boot I/O)
      - Explorer StartupDelayInMSec = 0 (removes Windows' artificial logon startup delay)
    Optionally, -InstantShell also configures per-user Winlogon\Shell to launch
    "winlite-pp.exe --shell-boot" before Explorer paints the taskbar (zero-frame flash).
.PARAMETER Uninstall
    Removes the "WinLitePP" scheduled task and restores default Explorer shell if
    Winlogon\Shell points to winlite-pp.exe.
.PARAMETER ExePath
    Optional explicit path to winlite-pp.exe. Auto-detected if omitted.
.PARAMETER InstantShell
    Opt-in: sets HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\Shell to
    "<ExePath>" --shell-boot so WinLite++ starts before explorer.exe paints Shell_TrayWnd.
#>
[CmdletBinding()]
param(
    [switch]$Uninstall,
    [string]$ExePath = "",
    [switch]$InstantShell
)

$ErrorActionPreference = "Stop"
$TaskName = "WinLitePP"
$SerializeKeyPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize"
$WinlogonKeyPath  = "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon"

# Self-elevate if not running as Administrator
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    if ($Uninstall)    { $argList += "-Uninstall" }
    if ($InstantShell) { $argList += "-InstantShell" }
    if ($ExePath)      { $argList += @("-ExePath", "`"$ExePath`"") }
    Start-Process -FilePath (Get-Process -Id $PID).Path -Verb RunAs -ArgumentList $argList | Out-Null
    exit 0
}

if ($Uninstall) {
    $existing = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
    if ($existing) {
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
        Write-Host "Removed scheduled task '$TaskName'." -ForegroundColor Green
    } else {
        Write-Host "Scheduled task '$TaskName' was not installed." -ForegroundColor Yellow
    }

    # Restore default explorer.exe shell if -InstantShell had replaced HKCU Winlogon\Shell
    if (Test-Path $WinlogonKeyPath) {
        $shellProp = Get-ItemProperty -Path $WinlogonKeyPath -Name "Shell" -ErrorAction SilentlyContinue
        if ($null -ne $shellProp -and $shellProp.Shell -match "winlite-pp\.exe") {
            Remove-ItemProperty -Path $WinlogonKeyPath -Name "Shell" -ErrorAction Stop
            Write-Host "Removed HKCU Winlogon\Shell override (reverted to default explorer.exe)." -ForegroundColor Green
        }
    }

    # Report StartupDelayInMSec status without unexpectedly reverting user-wide tuning
    if (Test-Path $SerializeKeyPath) {
        $delayProp = Get-ItemProperty -Path $SerializeKeyPath -Name "StartupDelayInMSec" -ErrorAction SilentlyContinue
        if ($null -ne $delayProp -and $delayProp.StartupDelayInMSec -eq 0) {
            Write-Host "Note: HKCU\...\Explorer\Serialize\StartupDelayInMSec was left at 0 (safe; delete or change it if you want Windows' default startup delay back)." -ForegroundColor Cyan
        }
    }
    exit 0
}

if (-not $ExePath) {
    $scriptDir = Split-Path -Parent $PSCommandPath
    $candidates = @(
        (Join-Path $scriptDir "build\winlite-pp.exe"),
        (Join-Path $scriptDir "winlite-pp.exe"),
        (Join-Path $scriptDir "build\Release\winlite-pp.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) {
            $ExePath = (Resolve-Path $c).Path
            break
        }
    }
}

if (-not $ExePath -or -not (Test-Path -Path $ExePath -PathType Leaf)) {
    throw "Could not find winlite-pp.exe. Build it first or pass -ExePath <full-path>."
}

$ExePath = (Resolve-Path -Path $ExePath).Path
if (-not [System.IO.Path]::IsPathRooted($ExePath)) {
    throw "ExePath must be a full rooted path (got '$ExePath'). Aborting to keep Windows logon safe."
}

$workDir = Split-Path -Parent $ExePath
$hookDll = Join-Path $workDir "winlite-pp-hook.dll"
if (-not (Test-Path -Path $hookDll -PathType Leaf)) {
    Write-Warning "Sibling hook DLL not found at '$hookDll'. Taskbar suppression will fall back to WinEventHooks + ABS_AUTOHIDE."
}

$userId = [Security.Principal.WindowsIdentity]::GetCurrent().Name

# Build clean Task Scheduler XML for exact PT0S delay, Priority=2, & HighestAvailable run level
$xml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.4" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>WinLite++ lightweight native C++20 desktop shell (instant logon, elevated admin-window parity)</Description>
  </RegistrationInfo>
  <Triggers>
    <LogonTrigger>
      <Enabled>true</Enabled>
      <UserId>$([Security.SecurityElement]::Escape($userId))</UserId>
      <Delay>PT0S</Delay>
    </LogonTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>$([Security.SecurityElement]::Escape($userId))</UserId>
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>HighestAvailable</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <AllowHardTerminate>true</AllowHardTerminate>
    <StartWhenAvailable>true</StartWhenAvailable>
    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>
    <IdleSettings>
      <StopOnIdleEnd>false</StopOnIdleEnd>
      <RestartOnIdle>false</RestartOnIdle>
    </IdleSettings>
    <AllowStartOnDemand>true</AllowStartOnDemand>
    <Enabled>true</Enabled>
    <Hidden>false</Hidden>
    <RunOnlyIfIdle>false</RunOnlyIfIdle>
    <WakeToRun>false</WakeToRun>
    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>
    <Priority>2</Priority>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>$([Security.SecurityElement]::Escape($ExePath))</Command>
      <WorkingDirectory>$([Security.SecurityElement]::Escape($workDir))</WorkingDirectory>
    </Exec>
  </Actions>
</Task>
"@

Register-ScheduledTask -TaskName $TaskName -Xml $xml -Force | Out-Null

# Remove Windows' artificial Explorer logon startup delay
if (-not (Test-Path $SerializeKeyPath)) {
    New-Item -Path $SerializeKeyPath -Force | Out-Null
}
New-ItemProperty -Path $SerializeKeyPath -Name "StartupDelayInMSec" -PropertyType DWord -Value 0 -Force | Out-Null

Write-Host "Installed scheduled task '$TaskName' for $ExePath (PT0S logon, Priority=2, RunLevel=HighestAvailable)." -ForegroundColor Green
Write-Host "Set HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize\StartupDelayInMSec = 0." -ForegroundColor Green

if ($InstantShell) {
    if (-not (Test-Path $WinlogonKeyPath)) {
        New-Item -Path $WinlogonKeyPath -Force | Out-Null
    }
    $shellCmd = "`"$ExePath`" --shell-boot"
    New-ItemProperty -Path $WinlogonKeyPath -Name "Shell" -PropertyType String -Value $shellCmd -Force | Out-Null
    Write-Host "Enabled InstantShell: HKCU\...\Winlogon\Shell = $shellCmd" -ForegroundColor Green
    Write-Host "WinLite++ will now launch before Explorer paints Shell_TrayWnd (zero-frame flash)." -ForegroundColor Green
    Write-Host "Recovery tip: press Ctrl+Shift+Esc -> File -> Run new task ->" -ForegroundColor Yellow
    Write-Host '  reg delete "HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" /v Shell /f' -ForegroundColor Yellow
    Write-Host "  (or run .\install-startup.ps1 -Uninstall)" -ForegroundColor Yellow
}
