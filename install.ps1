# Installs (or with -Uninstall removes) Canon Old EOS Camera Driver straight from a build. Run from an elevated PowerShell.
#   - copies the app, the control panel and the virtual-camera media source to C:\Program Files\Canon Old EOS Camera Driver
#   - registers the media source COM class in HKLM (Frame Server loads it as LocalService)
#   - creates C:\ProgramData\Canon Old EOS Camera Driver\logs (writable by LocalService and users)
#   - adds the app to the current user's startup (HKCU Run)
param(
    [switch]$Uninstall,
    [ValidateSet('Release', 'Debug')] [string]$Config = 'Release',
    [switch]$NoStart
)
$ErrorActionPreference = 'Stop'

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script from an elevated (Administrator) PowerShell.'
}

$appName = 'Canon Old EOS Camera Driver'
$src = Join-Path $PSScriptRoot "out\build-$Config"
$dest = Join-Path $env:ProgramFiles $appName
$dll = Join-Path $dest 'CanonOldEosCameraSource.dll'
$exe = Join-Path $dest 'CanonOldEosCamera.exe'
$logs = Join-Path $env:ProgramData "$appName\logs"
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

function Stop-App {
    $p = Get-Process CanonOldEosCamera, CanonOldEosCameraPanel -ErrorAction SilentlyContinue
    if ($p) {
        $p | Stop-Process -Force
        Start-Sleep -Milliseconds 800
    }
}

function Stop-FrameServer {
    # Frame Server keeps the media source DLL loaded; stopping it releases the file. It restarts on demand.
    foreach ($name in 'FrameServerMonitor', 'FrameServer') {
        $svc = Get-Service $name -ErrorAction SilentlyContinue
        if ($svc -and $svc.Status -ne 'Stopped') {
            Stop-Service $name -Force -ErrorAction SilentlyContinue
        }
    }
    Start-Sleep -Milliseconds 500
}

function Invoke-Regsvr([string]$arguments) {
    $p = Start-Process regsvr32.exe -ArgumentList $arguments -Wait -PassThru -WindowStyle Hidden
    return $p.ExitCode
}

Stop-App

if ($Uninstall) {
    Remove-ItemProperty -Path $runKey -Name $appName -ErrorAction SilentlyContinue
    if (Test-Path $dll) { Invoke-Regsvr "/u /s `"$dll`"" | Out-Null }
    Stop-FrameServer
    if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
    Write-Host "$appName removed. Logs are kept in" (Split-Path $logs)
    return
}

foreach ($f in 'CanonOldEosCamera.exe', 'CanonOldEosCameraSource.dll', 'panel\CanonOldEosCameraPanel.exe') {
    if (-not (Test-Path (Join-Path $src $f))) { throw "Missing $f in $src. Run build.ps1 first." }
}

New-Item -ItemType Directory -Force $dest | Out-Null
New-Item -ItemType Directory -Force $logs | Out-Null
# LocalService (S-1-5-19) and Users (S-1-5-32-545) may write logs.
icacls (Split-Path $logs) /grant '*S-1-5-19:(OI)(CI)M' '*S-1-5-32-545:(OI)(CI)M' | Out-Null

$files = 'CanonOldEosCamera.exe', 'CanonOldEosCamera.pdb', 'CanonOldEosCameraSource.dll', 'CanonOldEosCameraSource.pdb', 'vcamtest.exe', 'ptptest.exe'
try {
    foreach ($f in $files) {
        $from = Join-Path $src $f
        if (Test-Path $from) { Copy-Item $from $dest -Force }
    }
} catch {
    Write-Host 'Media source is in use; restarting Frame Server to release it...'
    Stop-FrameServer
    foreach ($f in $files) {
        $from = Join-Path $src $f
        if (Test-Path $from) { Copy-Item $from $dest -Force }
    }
}

# The control panel folder is replaced as a whole.
robocopy (Join-Path $src 'panel') (Join-Path $dest 'panel') /MIR /NJH /NJS /NFL /NDL /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Copying the control panel failed ($LASTEXITCODE)" }

$code = Invoke-Regsvr "/s `"$dll`""
if ($code -ne 0) { throw "regsvr32 failed with exit code $code" }

Set-ItemProperty -Path $runKey -Name $appName -Value "`"$exe`" --background"
Write-Host "Installed to $dest"

if (-not $NoStart) {
    # Start un-elevated through the shell so the app runs as the signed-in user.
    Start-Process explorer.exe -ArgumentList "`"$exe`""
    Write-Host "$appName started (look for the camera icon in the system tray)."
}
