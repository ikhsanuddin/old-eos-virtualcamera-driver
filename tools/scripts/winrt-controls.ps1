# Opens the webcam through WinRT MediaCapture and prints what the camera controls report.
# -Set tries changing each control, -Focus runs manual focus and then a single AF while frames flow.
param([string]$Like = '*EOS*', [switch]$Set, [switch]$Focus)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$m = [System.WindowsRuntimeSystemExtensions].GetMethods()
$asTaskOp = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
$asTaskAct = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0]
function Await($op, [type]$t) {
    $task = $asTaskOp.MakeGenericMethod($t).Invoke($null, @($op))
    try { if (-not $task.Wait(10000)) { throw 'timeout' } }
    catch { $e = $_.Exception; while ($e.InnerException) { $e = $e.InnerException }; throw ("{0} (0x{1:X8})" -f $e.Message, $e.HResult) }
    $task.Result
}
function AwaitAction($a) {
    $task = $asTaskAct.Invoke($null, @($a))
    try { if (-not $task.Wait(10000)) { throw 'timeout (async control never completed)' } }
    catch { $e = $_.Exception; while ($e.InnerException) { $e = $e.InnerException }; throw ("{0} (0x{1:X8})" -f $e.Message, $e.HResult) }
}
function Try-Step($name, [scriptblock]$b) { try { & $b; "  $name ok" } catch { "  $name FAILED: $_" } }
[Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.Capture.MediaCapture, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.Devices.ColorTemperaturePreset, Windows.Media.Devices, ContentType = WindowsRuntime] | Out-Null

$devs = Await ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture)) ([Windows.Devices.Enumeration.DeviceInformationCollection])
$d = $devs | Where-Object Name -like $Like | Select-Object -First 1
$s = New-Object Windows.Media.Capture.MediaCaptureInitializationSettings
$s.VideoDeviceId = $d.Id
$s.StreamingCaptureMode = [Windows.Media.Capture.StreamingCaptureMode]::Video
$s.MemoryPreference = [Windows.Media.Capture.MediaCaptureMemoryPreference]::Cpu
$mc = New-Object Windows.Media.Capture.MediaCapture
AwaitAction ($mc.InitializeAsync($s))
$v = $mc.VideoDeviceController

function Show {
    $e = $v.ExposureControl; $i = $v.IsoSpeedControl; $f = $v.FocusControl; $w = $v.WhiteBalanceControl; $c = $v.ExposureCompensationControl; $z = $v.ZoomControl
    "ExposureControl      supported=$($e.Supported) auto=$($e.Auto) min=$($e.Min) max=$($e.Max) value=$($e.Value)"
    "IsoSpeedControl      supported=$($i.Supported) auto=$($i.Auto) min=$($i.Min) max=$($i.Max) step=$($i.Step) value=$($i.Value)"
    "FocusControl         supported=$($f.Supported) modes=$($f.SupportedFocusModes -join ',') min=$($f.Min) max=$($f.Max) value=$($f.Value) mode=$($f.Mode)"
    "WhiteBalanceControl  supported=$($w.Supported) preset=$($w.Preset) min=$($w.Min) max=$($w.Max) step=$($w.Step) value=$($w.Value)"
    "ExposureCompensation supported=$($c.Supported) min=$($c.Min) max=$($c.Max) step=$($c.Step) value=$($c.Value)"
    "ZoomControl          supported=$($z.Supported) min=$($z.Min) max=$($z.Max) step=$($z.Step) value=$($z.Value)"
}
Show
if ($Set) {
    $i = $v.IsoSpeedControl; $w = $v.WhiteBalanceControl; $e = $v.ExposureControl; $z = $v.ZoomControl
    $orig = @{ iso = $i.Value; isoAuto = $i.Auto; exp = $e.Value; wb = $w.Preset; wbValue = $w.Value }
    "--- setting ISO 400, WB Daylight, shutter 1/60, zoom 1.5x"
    Try-Step 'ISO 400' { AwaitAction ($i.SetValueAsync(400)) }
    Try-Step 'WB Daylight' { AwaitAction ($w.SetPresetAsync([Windows.Media.Devices.ColorTemperaturePreset]::Daylight)) }
    Try-Step 'Shutter 1/60' { AwaitAction ($e.SetValueAsync([TimeSpan]::FromTicks(166667))) }
    $zs = New-Object Windows.Media.Devices.ZoomSettings; $zs.Value = 1.5; $zs.Mode = [Windows.Media.Devices.ZoomTransitionMode]::Direct
    Try-Step 'Zoom 1.5' { $z.Configure($zs) }
    Try-Step 'EV +1' { AwaitAction ($v.ExposureCompensationControl.SetValueAsync(1.0)) }
    Start-Sleep -Milliseconds 800
    Show
    "--- restoring"
    Try-Step 'ISO restore' { AwaitAction ($i.SetValueAsync([uint32]$orig.iso)) }
    Try-Step 'WB restore' { AwaitAction ($w.SetValueAsync([uint32]$orig.wbValue)) }
    Try-Step 'Shutter restore' { AwaitAction ($e.SetValueAsync($orig.exp)) }
    Try-Step 'EV 0' { AwaitAction ($v.ExposureCompensationControl.SetValueAsync(0.0)) }
    $zs.Value = 1.0; Try-Step 'Zoom 1.0' { $z.Configure($zs) }
    Start-Sleep -Milliseconds 800
    Show
}
if ($Focus) {
    [Windows.Media.Devices.FocusSettings, Windows.Media.Devices, ContentType = WindowsRuntime] | Out-Null
    [Windows.Media.Capture.Frames.MediaFrameReader, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
    $src = $null
    foreach ($kv in $mc.FrameSources) { if (-not $src) { $src = $kv.Value } }
    "frame source: $($src.GetType().FullName) id=$($src.Info.Id)"
    $reader = Await ($mc.CreateFrameReaderAsync($src, 'NV12')) ([Windows.Media.Capture.Frames.MediaFrameReader])
    $st = Await ($reader.StartAsync()) ([Windows.Media.Capture.Frames.MediaFrameReaderStartStatus])
    "frame reader: $st ($($src.CurrentFormat.VideoFormat.Width)x$($src.CurrentFormat.VideoFormat.Height))"
    Start-Sleep -Seconds 4   # live view start-up
    $f = $v.FocusControl
    "--- focus: manual 30, then single AF"
    $fs = New-Object Windows.Media.Devices.FocusSettings
    $fs.Mode = [Windows.Media.Devices.FocusMode]::Manual
    $fs.Value = [uint32]30
    Try-Step 'Configure manual 30' { $f.Configure($fs) }
    Try-Step 'SetValueAsync 30' { AwaitAction ($f.SetValueAsync(30)) }
    Start-Sleep -Milliseconds 500
    $fs2 = New-Object Windows.Media.Devices.FocusSettings
    $fs2.Mode = [Windows.Media.Devices.FocusMode]::Single
    $fs2.AutoFocusRange = [Windows.Media.Devices.AutoFocusRange]::FullRange
    Try-Step 'Configure single AF' { $f.Configure($fs2) }
    Try-Step 'FocusAsync' { AwaitAction ($f.FocusAsync()) }
    "FocusControl mode=$($f.Mode) value=$($f.Value) state=$($f.FocusState)"
    $frame = $reader.TryAcquireLatestFrame()
    "latest frame: $(if ($frame) { $frame.SystemRelativeTime } else { 'none' })"
    AwaitAction ($reader.StopAsync())
}
$mc.Dispose()
