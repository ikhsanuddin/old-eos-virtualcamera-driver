# Starts panelsim and the control panel from a build and checks that they work together: the panel connects, shows
# the test picture, sends a command when a button is pressed and says goodbye when it closes. -Screenshot saves the
# panel window (PrintWindow, so only that window) as a PNG. CI runs this after every build. It works locally too, as
# long as the tray app isn't running, since panelsim takes its place.
param(
    [ValidateSet('Release', 'Debug')] [string]$Config = 'Release',
    [string]$Screenshot,
    [int]$TimeoutSeconds = 60
)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot)
$build = Join-Path $root "out\build-$Config"
$sim = Join-Path $build 'panelsim.exe'
$panelExe = Join-Path $build 'panel\CanonOldEosCameraPanel.exe'
foreach ($f in $sim, $panelExe) {
    if (-not (Test-Path $f)) { throw "Missing $f. Run build.ps1 first." }
}
if (Get-Process CanonOldEosCamera -ErrorAction SilentlyContinue) {
    throw 'Close the tray app first. panelsim stands in for it.'
}

Add-Type -AssemblyName System.Drawing, UIAutomationClient, UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class PanelSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
}
'@
[PanelSmoke]::SetProcessDpiAwarenessContext([IntPtr]-4) | Out-Null

$log = Join-Path ([IO.Path]::GetTempPath()) "panelsim-$PID.log"
$simProcess = $null
$panelProcess = $null

function Wait-For([string]$what, [scriptblock]$check) {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $result = & $check
        if ($result) { return $result }
        if ($simProcess.HasExited) { throw "panelsim exited while waiting for $what" }
        Start-Sleep -Milliseconds 250
    }
    throw "Timed out waiting for $what"
}

function Test-Log([string]$command) {
    (Test-Path $log) -and (Select-String -Path $log -Pattern "^$command\s" -Quiet)
}

try {
    $simProcess = Start-Process $sim -RedirectStandardOutput $log -WindowStyle Hidden -PassThru
    Wait-For 'panelsim to start' { (Test-Path $log) -and (Select-String -Path $log -Pattern 'Publishing' -Quiet) } | Out-Null

    $panelProcess = Start-Process $panelExe -PassThru
    $hwnd = Wait-For 'the panel window' {
        $h = [PanelSmoke]::FindWindow('WinUIDesktopWin32WindowClass', 'Canon Old EOS Camera Driver')
        if ($h -ne [IntPtr]::Zero) { $h }
    }
    Wait-For 'the panel to connect' { Test-Log 'Hello' } | Out-Null
    Write-Host 'Panel connected'

    # Press Autofocus through UI Automation and check that the command reaches panelsim.
    $window = [Windows.Automation.AutomationElement]::FromHandle($hwnd)
    $byName = New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::NameProperty), 'Autofocus'
    $button = Wait-For 'the Autofocus button' { $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $byName) }
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Wait-For 'the AutoFocus command' { Test-Log 'AutoFocus' } | Out-Null
    Write-Host 'Autofocus button works'

    # Give live view a moment, then check that the window actually shows something: the test picture is colour bars,
    # so a working panel has plenty of different colours in it.
    Start-Sleep -Seconds 2
    $rect = New-Object PanelSmoke+RECT
    [PanelSmoke]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
    $bitmap = New-Object Drawing.Bitmap ($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $hdc = $graphics.GetHdc()
    [PanelSmoke]::PrintWindow($hwnd, $hdc, 2) | Out-Null   # PW_RENDERFULLCONTENT
    $graphics.ReleaseHdc($hdc)
    $graphics.Dispose()
    $colours = @{}
    for ($y = 0; $y -lt $bitmap.Height; $y += 8) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) { $colours[$bitmap.GetPixel($x, $y).ToArgb()] = $true }
    }
    if ($Screenshot) {
        $dir = Split-Path $Screenshot
        if ($dir) { New-Item -ItemType Directory -Force $dir | Out-Null }
        $bitmap.Save($Screenshot)
        Write-Host "Screenshot: $Screenshot ($($bitmap.Width)x$($bitmap.Height))"
    }
    $bitmap.Dispose()
    if ($colours.Count -lt 50) { throw "The panel looks empty ($($colours.Count) colours in the window)" }
    Write-Host "Panel shows the picture ($($colours.Count) colours)"

    [PanelSmoke]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_CLOSE
    Wait-For 'the panel to say goodbye' { Test-Log 'Bye' } | Out-Null
    if (-not $panelProcess.WaitForExit($TimeoutSeconds * 1000)) { throw 'The panel did not exit' }
    Write-Host 'Panel closed cleanly'
}
catch {
    if (Test-Path $log) {
        Write-Host '--- panelsim output'
        Get-Content $log | Write-Host
    }
    throw
}
finally {
    if ($panelProcess -and -not $panelProcess.HasExited) { $panelProcess | Stop-Process -Force }
    if ($simProcess -and -not $simProcess.HasExited) { $simProcess | Stop-Process -Force }
    Remove-Item $log -ErrorAction SilentlyContinue
}
Write-Host 'Smoke test passed'
